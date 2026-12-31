// SPDX-License-Identifier: GPL-2.0-or-later
#import "EuropeanSetup.h"
#include <TargetConditionals.h>

#import <CommonCrypto/CommonDigest.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <stdexcept>

namespace {
void Require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

NSData* Read(NSURL* path) {
    NSData* data = [NSData dataWithContentsOfURL:path options:NSDataReadingMappedAlways error:nullptr];
    Require(data != nil, "Could not read a setup file.");
    return data;
}

NSDictionary* JSON(NSURL* root, NSString* name) {
    return [NSJSONSerialization JSONObjectWithData:Read([root URLByAppendingPathComponent:name])
                                           options:0 error:nullptr];
}

NSString* Hash(const void* bytes, NSUInteger size) {
    Require(size <= UINT32_MAX, "Setup file is too large.");
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes, static_cast<CC_LONG>(size), digest);
    NSMutableString* result = [NSMutableString string];
    for (auto byte : digest) [result appendFormat:@"%02x", unsigned(byte)];
    return result;
}

NSString* Hash(NSData* data) { return Hash(data.bytes, data.length); }

uint64_t Number(const uint8_t* bytes, unsigned count) {
    uint64_t value = 0;
    for (unsigned i = 0; i < count; ++i) value |= uint64_t(bytes[i]) << (8 * i);
    return value;
}

NSDictionary* ReadRomDirectory(const uint8_t* fs, uint64_t fsSize, NSDictionary* inputs) {
    auto rr = [&](uint64_t offset, uint64_t count) {
        Require(offset <= fsSize - 0x1000 && count <= fsSize - 0x1000 - offset, "Invalid RomFS entry.");
        return fs + 0x1000 + offset;
    };
    const auto* header = rr(0, 40);
    Require(Number(header, 4) == 40, "Unsupported RomFS header.");
    const auto dirs = Number(header + 12, 4), files = Number(header + 28, 4);
    const auto payload = Number(header + 36, 4);
    auto name = [&](uint64_t at, uint64_t size) {
        Require(size <= 1024 && size % 2 == 0, "Invalid RomFS name.");
        NSString* value = [[NSString alloc] initWithBytes:rr(at, size) length:size
                                                encoding:NSUTF16LittleEndianStringEncoding];
        Require(value != nil, "Invalid RomFS name.");
        return value;
    };
    NSMutableDictionary* found = [NSMutableDictionary dictionary];
    NSMutableSet* seenDirectories = [NSMutableSet set];
    constexpr uint64_t none = UINT32_MAX;
    std::function<uint64_t(uint64_t, NSString*, unsigned)> directory =
        [&](uint64_t at, NSString* parent, unsigned depth) -> uint64_t {
            Require(depth <= 32 && ![seenDirectories containsObject:@(at)], "Invalid RomFS directory tree.");
            [seenDirectories addObject:@(at)];
            const auto* entry = rr(dirs + at, 24);
            NSString* path = [parent stringByAppendingPathComponent:name(dirs + at + 24, Number(entry + 20, 4))];
            NSMutableSet* seenFiles = [NSMutableSet set];
            for (auto file = Number(entry + 12, 4); file != none;) {
                Require(![seenFiles containsObject:@(file)], "Invalid RomFS file list.");
                [seenFiles addObject:@(file)];
                const auto* item = rr(files + file, 32);
                NSString* key = [path stringByAppendingPathComponent:name(files + file + 32, Number(item + 28, 4))];
                if (inputs[key]) {
                    auto length = Number(item + 16, 8), offset = Number(item + 8, 8);
                    Require(length <= 16 * 1024 * 1024 && offset <= fsSize && !found[key],
                            "Invalid RomFS layout.");
                    found[key] = [NSData dataWithBytes:rr(payload + offset, length) length:length];
                }
                file = Number(item + 4, 4);
            }
            for (auto child = Number(entry + 8, 4); child != none;)
                child = directory(child, path, depth + 1);
            return Number(entry + 4, 4);
        };
    directory(0, @"original/romfs", 0);
    return found;
}

NSDictionary* ReadLayouts(NSData* rom, NSDictionary* fingerprint, NSDictionary* inputs) {
    auto read = [&](uint64_t offset, uint64_t count) {
        Require(offset <= rom.length && count <= rom.length - offset, "Invalid cartridge bounds.");
        return static_cast<const uint8_t*>(rom.bytes) + offset;
    };
    auto word = [&](uint64_t offset) { return Number(read(offset, 4), 4); };
    Require(std::memcmp(read(0x100, 4), "NCSD", 4) == 0,
            "Unsupported game container. Choose a decrypted .3ds or .cci cartridge (not .cia or .zip).");
    const uint64_t base = word(0x120) * 512;
    const uint64_t size = word(0x124) * 512;
    Require(base >= 512 && size >= 0x400 && base <= rom.length && size <= rom.length - base,
            "Invalid or truncated cartridge partition.");
    const auto* partition = read(base, size);
    Require(std::memcmp(read(base + 0x100, 4), "NCCH", 4) == 0,
            "Invalid game partition (missing NCCH header).");
    const uint64_t foundId = Number(read(base + 0x118, 8), 8);
    const uint64_t expectedId = std::strtoull([fingerprint[@"program_id"] UTF8String], nullptr, 16);
    if (foundId != expectedId) {
        const char* detected = foundId == 0x0004000000125500ULL ? "Majora's Mask 3D USA"
            : foundId == 0x0004000000125600ULL ? "Majora's Mask 3D EUR"
            : foundId == 0x00040000000C5500ULL ? "Majora's Mask 3D JPN"
            : "a different 3DS title";
        throw std::runtime_error(std::string("Found ") + detected +
                                 " — choose a decrypted USA Rev 1 or European Rev 1 cartridge.");
    }
    Require((read(base + 0x18f, 1)[0] & 4) != 0,
            "This dump is still encrypted. Decrypt it on your 3DS with GodMode9 or a desktop 7.x decryptor.");
    const auto fsOffset = word(base + 0x1b0) * 512;
    const auto fsSize = word(base + 0x1b4) * 512;
    Require(fsSize >= 0x1000 && fsOffset <= size && fsSize <= size - fsOffset, "Invalid RomFS.");
    Require(std::memcmp(partition + fsOffset, "IVFC", 4) == 0,
            "Partition 0 is still encrypted (RomFS IVFC header is unreadable). Decrypt it on your 3DS with GodMode9 or a desktop 7.x decryptor.");
    const uint64_t remaster = Number(read(base + 0x20e, 2), 2);
    const uint64_t expectedRemaster = [fingerprint[@"remaster_version"] unsignedIntValue];
    if (remaster != expectedRemaster) {
        if (remaster == 0)
            throw std::runtime_error("Found base version (Rev 0) — decrypted Rev 1 (1.1) is required.");
        throw std::runtime_error("Unsupported game revision — decrypted Rev 1 (1.1) is required.");
    }
    Require(size == [fingerprint[@"main_partition_bytes"] unsignedLongLongValue],
            "Unsupported or incomplete cartridge partition size. Use a clean unmodified Rev 1 dump.");
    Require([Hash(partition, size) isEqual:fingerprint[@"main_partition_sha256"]],
            "Decrypted cartridge appears modified or corrupted (SHA-256 mismatch). Use a clean unmodified dump.");
    return ReadRomDirectory(partition + fsOffset, fsSize, inputs);
}

void Write(NSData* data, NSURL* url) {
    Require([NSFileManager.defaultManager createDirectoryAtURL:[url URLByDeletingLastPathComponent]
                                    withIntermediateDirectories:YES attributes:nil error:nullptr] &&
            [data writeToURL:url options:NSDataWritingAtomic error:nullptr], "Could not write HUD setup files.");
}

NSData* Reconstruct(NSDictionary* item, NSDictionary* sources) {
    const auto size = [item[@"size"] unsignedIntegerValue];
    Require(size <= 16 * 1024 * 1024, "Invalid HUD output size.");
    NSMutableData* output = [sources[item[@"base"]] mutableCopy];
    Require(output != nil, "Missing HUD source.");
    output.length = size;
    auto* bytes = static_cast<uint8_t*>(output.mutableBytes);
    for (NSDictionary* op in item[@"ops"]) {
        const auto at = [op[@"at"] unsignedIntegerValue];
        if (op[@"byte"]) {
            Require(at < size, "Invalid HUD byte edit.");
            bytes[at] = [op[@"byte"] unsignedCharValue];
        } else {
            NSData* source = sources[op[@"copy"]];
            const auto offset = [op[@"offset"] unsignedIntegerValue], count = [op[@"length"] unsignedIntegerValue];
            Require(source && at <= size && count <= size - at &&
                    offset <= source.length && count <= source.length - offset, "Invalid HUD copy.");
            std::memcpy(bytes + at, static_cast<const uint8_t*>(source.bytes) + offset, count);
        }
    }
    Require([Hash(output) isEqual:item[@"sha256"]], "Reconstructed HUD failed verification.");
    return output;
}
NSData* Decode(NSString* value) {
    NSData* data = [[NSData alloc] initWithBase64EncodedString:value options:0];
    Require(data != nil, "Invalid HUD patch data.");
    return data;
}

void Replace(NSMutableData* data, NSDictionary* op) {
    const auto at = [op[@"at"] unsignedIntegerValue];
    NSData* before = Decode(op[@"before"]);
    NSData* after = Decode(op[@"after"]);
    Require(before.length == after.length && at <= data.length && after.length <= data.length - at,
            "Invalid HUD patch bounds.");
    const NSRange range = NSMakeRange(at, before.length);
    NSData* current = [data subdataWithRange:range];
    NSData* alternate = op[@"alternate"] ? Decode(op[@"alternate"]) : nil;
    Require([current isEqual:before] || [current isEqual:after] || [current isEqual:alternate],
            "HUD patch does not match the reconstructed archive.");
    [data replaceBytesInRange:range withBytes:after.bytes];
}

NSMutableData* AuthoredHUD(NSData* data, NSDictionary* recipe) {
    NSString* hash = Hash(data);
    if ([hash isEqual:recipe[@"sha256"]]) return [data mutableCopy];
    for (NSDictionary* variant in recipe[@"source_variants"]) {
        if (![hash isEqual:variant[@"sha256"]]) continue;
        NSMutableData* normalized = [data mutableCopy];
        for (NSDictionary* op in variant[@"normalize"]) Replace(normalized, op);
        data = normalized;
        break;
    }
    Require([Hash(data) isEqual:recipe[@"source_sha256"]], "The HUD archive did not match the upgrade recipe.");
    const auto size = [recipe[@"size"] unsignedIntegerValue];
    Require(size > 0 && size <= 512 * 1024, "Invalid HUD archive size.");
    NSMutableData* upgraded = [NSMutableData dataWithCapacity:size];
    for (NSDictionary* op in recipe[@"ops"]) {
        if (op[@"copy"]) {
            const auto offset = [op[@"copy"] unsignedIntegerValue], count = [op[@"size"] unsignedIntegerValue];
            Require(offset <= data.length && count <= data.length - offset, "Invalid HUD archive copy.");
            [upgraded appendBytes:static_cast<const uint8_t*>(data.bytes) + offset length:count];
        } else {
            [upgraded appendData:Decode(op[@"data"])];
        }
        Require(upgraded.length <= size, "HUD archive exceeded its expected size.");
    }
    Require(upgraded.length == size && [Hash(upgraded) isEqual:recipe[@"sha256"]], "HUD archive failed verification.");
    return upgraded;
}

void UpgradeHUD(NSURL* resources, NSURL* mods, NSURL* dataRoot) {
    NSURL* hud = [resources URLByAppendingPathComponent:@"hud"];
    NSURL* main = [mods URLByAppendingPathComponent:@"romfs/layout/Joker.Main.New.gar"];
    NSURL* play = [mods URLByAppendingPathComponent:@"romfs/layout/Joker.Main.Play.gar"];
    NSDictionary* spec = JSON(hud, @"upgrade.json");
    NSMutableData* archive = AuthoredHUD(Read(main), JSON(hud, @"layout.json"));
    Require(archive.length == [spec[@"archive_size"] unsignedIntegerValue], "HUD texture layout failed verification.");
    for (NSDictionary* op in spec[@"ops"]) Replace(archive, op);
    Write(archive, main);
    NSMutableData* playLayout = AuthoredHUD(Read(play), JSON(hud, @"play.json"));
    NSDictionary* playTexture = spec[@"play_texture"];
    Require([Hash(playLayout) isEqual:playTexture[@"before_sha256"]], "HUD B texture layout failed verification.");
    for (NSDictionary* op in playTexture[@"ops"]) Replace(playLayout, op);
    Require([Hash(playLayout) isEqual:playTexture[@"after_sha256"]], "HUD B texture failed verification.");
    Write(playLayout, play);
    NSString* name = spec[@"texture"];
    Require(name.length && [name.lastPathComponent isEqual:name], "Invalid HUD texture name.");
    NSData* texture = Read([hud URLByAppendingPathComponent:name]);
    Require([Hash(texture) isEqual:spec[@"texture_sha256"]], "HUD texture failed verification.");
    NSURL* textures = [dataRoot URLByAppendingPathComponent:@"Azahar/load/textures/0004000000125500/CUSTOM_HUD"];
    Write(texture, [textures URLByAppendingPathComponent:name]);
#if TARGET_OS_TV
    NSURL* config = [textures.URLByDeletingLastPathComponent URLByAppendingPathComponent:@"pack.json"];
    if (![NSFileManager.defaultManager fileExistsAtPath:config.path]) {
        Write([@"{\"options\":{\"skip_mipmap\":true,\"flip_png_files\":true,\"use_new_hash\":true},\"textures\":{}}"
                  dataUsingEncoding:NSUTF8StringEncoding], config);
    }
#endif
}
CGImageRef DecodePNG(NSData* data) {
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, nullptr);
    if (!source) return nullptr;
    CGImageRef image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
    CFRelease(source);
    return image;
}

// Both managed atlases are straight RGBA8. Keep the original channel values,
// including translucent pixels, while copying the shared 8x button cells.
bool IsRgbaAtlas(CGImageRef image, size_t width, size_t height) {
    return image && CGImageGetWidth(image) == width && CGImageGetHeight(image) == height &&
           CGImageGetBitsPerComponent(image) == 8 && CGImageGetBitsPerPixel(image) == 32 &&
           CGImageGetBytesPerRow(image) == width * 4 && CGImageGetBitmapInfo(image) == kCGImageAlphaLast;
}

// ImageIO can expose a PNG through a premultiplied or padded backing
// buffer on device. Normalize that format before addressing atlas cells.
NSData* RgbaPixels(CGImageRef image, size_t width, size_t height) {
    if (!image || CGImageGetWidth(image) != width || CGImageGetHeight(image) != height)
        return nil;
    if (IsRgbaAtlas(image, width, height)) {
        NSData* data = CFBridgingRelease(CGDataProviderCopyData(CGImageGetDataProvider(image)));
        if (data.length == width * height * 4) return data;
    }
    NSMutableData* data = [NSMutableData dataWithLength:width * height * 4];
    auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    constexpr auto bitmap = static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) |
                            kCGBitmapByteOrder32Big;
    auto context = CGBitmapContextCreate(data.mutableBytes, width, height, 8, width * 4, space,
                                         bitmap);
    CGColorSpaceRelease(space);
    if (!context) return nil;
    CGContextSetBlendMode(context, kCGBlendModeCopy);
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    CGContextRelease(context);
    auto* pixels = static_cast<uint8_t*>(data.mutableBytes);
    for (size_t i = 0; i < data.length; i += 4) {
        const unsigned alpha = pixels[i + 3];
        if (alpha && alpha < 255) {
            for (size_t c = 0; c < 3; ++c)
                pixels[i + c] = std::min(255u, (pixels[i + c] * 255u + alpha / 2) / alpha);
        }
    }
    return data;
}

NSData* UpdateButtonCells(NSData* original, NSData* artwork, bool updateButtons) {
    CGImageRef oldAtlas = DecodePNG(original);
    CGImageRef newAtlas = DecodePNG(artwork);
    NSData* result = nil;
    const size_t oldScale = oldAtlas && CGImageGetWidth(oldAtlas) == 4096 ? 1 : 2;
    NSData* oldPixels = RgbaPixels(oldAtlas, 4096 / oldScale, 2048 / oldScale);
    NSData* newPixels = RgbaPixels(newAtlas, 4096, 2048);
    constexpr size_t stride = 4096 * 4;
    if (oldPixels && newPixels) {
        const auto* oldBytes = static_cast<const uint8_t*>(oldPixels.bytes);
        const auto* newBytes = static_cast<const uint8_t*>(newPixels.bytes);
        struct Cell { size_t x, y, width, height; };
        constexpr Cell shoulder{2176, 1152, 512, 256};
        constexpr Cell cells[] = {
            {193 * 8, 8, 26 * 8, 26 * 8},     // Idle cross
            {40 * 8, 40 * 8, 26 * 8, 26 * 8}, // Cross with Tatl's red dot
            shoulder, {60, 0, 312, 312}, {380, 0, 312, 312},
        };
        size_t cellCount = updateButtons ? std::size(cells) : 2;
        if (!updateButtons && oldScale == 1) {
            // The aliases may have distinct artwork outside the button cells.
            // Migrate the known stock shoulder while retaining custom artwork.
            auto previousShoulder = [NSMutableData dataWithCapacity:shoulder.width * shoulder.height * 4];
            for (size_t y = shoulder.y; y < shoulder.y + shoulder.height; ++y)
                [previousShoulder appendBytes:oldBytes + y * stride + shoulder.x * 4
                                       length:shoulder.width * 4];
            if ([Hash(previousShoulder) isEqual:@"89df20be3d6b7898f8e3223270f8145890a09a6c077eecd465f9f7c23bf91a10"])
                cellCount = 3;
        }
        bool unchanged = oldScale == 1;
        for (size_t i = 0; unchanged && i < cellCount; ++i) {
            const auto& cell = cells[i];
            for (size_t y = cell.y; unchanged && y < cell.y + cell.height; ++y) {
                const size_t offset = y * stride + cell.x * 4;
                unchanged = std::memcmp(oldBytes + offset, newBytes + offset, cell.width * 4) == 0;
            }
        }
        if (unchanged) {
            CGImageRelease(oldAtlas);
            CGImageRelease(newAtlas);
            return original;
        }
        NSMutableData* pixels = [NSMutableData dataWithLength:newPixels.length];
        auto* dest = static_cast<uint8_t*>(pixels.mutableBytes);
        if (oldScale == 1) {
            std::memcpy(dest, oldBytes, oldPixels.length);
        } else {
            for (size_t y = 0; y < 2048; y++) {
                for (size_t x = 0; x < 4096; x++) {
                    std::memcpy(dest + y * stride + x * 4,
                                oldBytes + (y / oldScale) * (stride / oldScale) + (x / oldScale) * 4, 4);
                }
            }
        }
        for (size_t i = 0; i < cellCount; i++) {
            const auto& cell = cells[i];
            for (size_t y = cell.y; y < cell.y + cell.height; y++) {
                const size_t offset = y * stride + cell.x * 4;
                std::memcpy(dest + offset, newBytes + offset, cell.width * 4);
            }
        }
        auto provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto image = provider ? CGImageCreate(4096, 2048, 8, 32, stride, space,
                                             kCGImageAlphaLast, provider, nullptr, false,
                                             kCGRenderingIntentDefault) : nullptr;
        CGColorSpaceRelease(space);
        NSMutableData* png = [NSMutableData data];
        auto output = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)png, CFSTR("public.png"), 1, nullptr);
        if (image && output) {
            CGImageDestinationAddImage(output, image, nullptr);
            if (CGImageDestinationFinalize(output)) result = png;
        }
        if (output) CFRelease(output);
        if (image) CGImageRelease(image);
        if (provider) CGDataProviderRelease(provider);
    }
    if (oldAtlas) CGImageRelease(oldAtlas);
    if (newAtlas) CGImageRelease(newAtlas);
    return result;
}

} // namespace

void RefreshInstalledHudButtons(NSURL* dataRoot, NSURL* resources) {
    @autoreleasepool {
        try {
            NSURL* hud = [resources URLByAppendingPathComponent:@"hud"];
            NSDictionary* spec = JSON(hud, @"upgrade.json");
            NSString* name = spec[@"texture"];
            Require(name.length && [name.lastPathComponent isEqual:name], "Invalid HUD texture name.");
            NSURL* textures = [dataRoot URLByAppendingPathComponent:@"Azahar/load/textures/0004000000125500"];
            NSURL* sharedAtlas = [textures URLByAppendingPathComponent:
                [@"CUSTOM_HUD/" stringByAppendingString:name]];
            NSData* existing = [NSData dataWithContentsOfURL:sharedAtlas];
            NSArray<NSString*>* previousShared = @[
                @"389ebce50dd85df917d899ca8d150de42c3f78dec213e2b1754218251431736b",
                @"4c60d2cb70d0729a7b805e8a73cffb5a9d22720d8bd73dde9d5c9efecfbdeb7d",
                @"1247bafff49f09367bf3d58fb322e555c124aa92542bae5a69bf24836a8cdfb1",
                @"82f0ec573259edce30df2f0077baaafe7a521e1b46623647cb580c6847381f7d"
            ];
            const bool updateShared = existing && [previousShared containsObject:Hash(existing)];
            NSArray<NSString*>* previousLocal = @[
                @"83524d7c818fb364d54b05eafd3786b5ecbf0757abf42076a8851b2565bf1337",
                @"679e6ec2b32bdd5f281c8aa8975ca3445f5fd880ac375622c878a24c15758f52",
                @"ba5ccafcde3e1577aadf9759cd26b56c539c253d4061da002854a667fe8fb5ef"
            ];
            NSData* artwork = Read([hud URLByAppendingPathComponent:name]);
            Require([Hash(artwork) isEqual:spec[@"texture_sha256"]], "HUD texture failed verification.");
            if (updateShared) Write(artwork, sharedAtlas);
            for (NSString* alias in @[@"A4890349AF9FFFB4", @"E2CEBCB19DA2608F"]) {
                NSURL* target = [textures URLByAppendingPathComponent:
                    [NSString stringWithFormat:@"ReMaskedHUD/tex1_512x256_%@_13_mip0.png", alias]];
                NSData* installed = [NSData dataWithContentsOfURL:target];
                if (!installed) continue;
                // These aliases belong to the app's HUD, separate from user texture packs.
                NSData* atlas = UpdateButtonCells(installed, artwork,
                    [previousLocal containsObject:Hash(installed)]);
                if (atlas && atlas != installed) Write(atlas, target);
                else if (!atlas) NSLog(@"ReMasked HUD atlas could not be decoded: %@", alias);
            }
        } catch (const std::exception& failure) {
            NSLog(@"ReMasked HUD refresh: %s", failure.what());
        }
    }
}

uint64_t CartridgeProgramID(NSURL* input) {
    NSFileHandle* stream = [NSFileHandle fileHandleForReadingFromURL:input error:nullptr];
    if (!stream) return 0;
    NSData* ncsd = [stream readDataUpToLength:512 error:nullptr];
    if (ncsd.length != 512) return 0;
    const auto* header = static_cast<const uint8_t*>(ncsd.bytes);
    if (std::memcmp(header + 0x100, "NCSD", 4) != 0) return 0;
    const auto partition = Number(header + 0x120, 4) * 512;
    if (partition < 512 || ![stream seekToOffset:partition error:nullptr]) return 0;
    NSData* ncch = [stream readDataUpToLength:512 error:nullptr];
    const auto* bytes = static_cast<const uint8_t*>(ncch.bytes);
    return ncch.length == 512 && std::memcmp(bytes + 0x100, "NCCH", 4) == 0 && (bytes[0x18f] & 4)
        ? Number(bytes + 0x118, 8) : 0;
}

NSString* DiagnoseAppleROM(NSURL* input) {
    NSFileHandle* stream = [NSFileHandle fileHandleForReadingFromURL:input error:nullptr];
    if (!stream) return @"Could not open the selected cartridge file.";
    NSData* ncsd = [stream readDataUpToLength:512 error:nullptr];
    if (ncsd.length != 512 || std::memcmp(static_cast<const uint8_t*>(ncsd.bytes) + 0x100, "NCSD", 4) != 0) {
        return @"Unsupported game container. Choose a decrypted .3ds or .cci cartridge (not .cia or .zip).";
    }
    const auto* header = static_cast<const uint8_t*>(ncsd.bytes);
    const uint64_t base = Number(header + 0x120, 4) * 512;
    const uint64_t size = Number(header + 0x124, 4) * 512;
    if (base < 512 || size < 0x400 || ![stream seekToOffset:base error:nullptr]) {
        return @"Invalid or truncated cartridge partition.";
    }
    NSData* ncch = [stream readDataUpToLength:0x210 error:nullptr];
    if (ncch.length < 0x210) return @"Invalid or truncated game partition.";
    const auto* bytes = static_cast<const uint8_t*>(ncch.bytes);
    if (std::memcmp(bytes + 0x100, "NCCH", 4) != 0) {
        return @"Invalid game partition (missing NCCH header).";
    }
    const uint64_t programId = Number(bytes + 0x118, 8);
    if (programId != 0x0004000000125500ULL && programId != 0x0004000000125600ULL) {
        if (programId == 0x00040000000C5500ULL) {
            return @"Found Majora's Mask 3D Japanese edition — a decrypted USA Rev 1 or European Rev 1 cartridge is required.";
        }
        return [NSString stringWithFormat:@"Found Title ID %016llX — a decrypted USA Rev 1 or European Rev 1 Majora's Mask 3D cartridge is required.",
                static_cast<unsigned long long>(programId)];
    }
    if ((bytes[0x18f] & 4) == 0) {
        return @"This dump is still encrypted. Decrypt it on your 3DS with GodMode9 or a desktop 7.x decryptor.";
    }
    const uint64_t romfsOffset = Number(bytes + 0x1b0, 4) * 512;
    const uint64_t romfsSize = Number(bytes + 0x1b4, 4) * 512;
    if (romfsOffset >= 0x200 && romfsSize >= 0x1000 && romfsOffset + 4 <= size &&
        [stream seekToOffset:base + romfsOffset error:nullptr]) {
        NSData* magic = [stream readDataUpToLength:4 error:nullptr];
        if (magic.length != 4 || std::memcmp(magic.bytes, "IVFC", 4) != 0) {
            return @"Partition 0 is still encrypted (RomFS IVFC header is unreadable). Decrypt it on your 3DS with GodMode9 or a desktop 7.x decryptor.";
        }
    }
    const uint64_t remaster = Number(bytes + 0x20e, 2);
    if (remaster == 0) {
        return @"Found base version (Rev 0) — decrypted Rev 1 (1.1) is required.";
    }
    if (remaster != 2) {
        return [NSString stringWithFormat:@"Unsupported game revision (found remaster %llu, expected 2 for Rev 1).",
                static_cast<unsigned long long>(remaster)];
    }
    return nil;
}

NSString* PrepareAppleROM(NSURL* input, NSURL* dataRoot, NSURL* inputRoot, NSURL* destination,
                          bool european) {
    NSFileManager* files = NSFileManager.defaultManager;
    NSURL* stage = [dataRoot URLByAppendingPathComponent:
        [@".rom-setup-" stringByAppendingString:NSUUID.UUID.UUIDString]];
    NSURL* stagedROM = [stage URLByAppendingPathComponent:@"game.3ds"];
    NSURL* stagedMods = [stage URLByAppendingPathComponent:@"mods"];
    NSURL* mods = [dataRoot URLByAppendingPathComponent:@"Azahar/load/mods/0004000000125500"];
    NSString* error = nil;
    bool installedMods = false;
    const BOOL access = [input startAccessingSecurityScopedResource];
    try {
        Require([files createDirectoryAtURL:stage withIntermediateDirectories:YES attributes:nil error:nullptr],
                "Could not create a setup folder.");
        if (destination)
            Require([files copyItemAtURL:input toURL:stagedROM error:nullptr], "Could not copy the selected cartridge.");
        NSURL* resources = [NSBundle.mainBundle.resourceURL URLByAppendingPathComponent:@"EuropeanSetup"];
        NSDictionary* manifest = JSON(resources, @"supported-rom.json");
        NSDictionary* fingerprint = manifest;
        if (european) {
            fingerprint = nil;
            for (NSDictionary* entry in manifest[@"regional_candidates"])
                if ([entry[@"region"] isEqual:@"EUR"]) fingerprint = entry;
        }
        Require(fingerprint != nil, "Missing cartridge fingerprint.");
        NSDictionary* recipe = JSON(resources, @"android-layout-recipe.json");
        NSDictionary* inputs = recipe[@"inputs"];
        NSMutableDictionary* sources = [ReadLayouts(Read(destination ? stagedROM : input), fingerprint, inputs) mutableCopy];
        for (NSString* key in inputs) {
            if ([key hasPrefix:@"restoration/"]) {
                NSURL* patch = [inputRoot URLByAppendingPathComponent:key];
                Require([files fileExistsAtPath:patch.path],
                        "Add the verified Project Restoration inputs to the app's restoration folder.");
                sources[key] = Read(patch);
            }
            NSData* data = sources[key];
            Require(data && [Hash(data) isEqual:inputs[key]], "A HUD source file failed verification.");
        }
        NSArray* outputs = recipe[@"files"];
        Require(outputs.count > 0, "Missing HUD recipe.");
        for (NSDictionary* item in outputs) {
            NSData* bytes = Reconstruct(item, sources);
            Write(bytes, [stagedMods URLByAppendingPathComponent:item[@"output"]]);
        }
        UpgradeHUD(resources, stagedMods, dataRoot);
        if (![files fileExistsAtPath:mods.path]) {
            Require([files createDirectoryAtURL:mods.URLByDeletingLastPathComponent
                    withIntermediateDirectories:YES attributes:nil error:nullptr] &&
                    [files moveItemAtURL:stagedMods toURL:mods error:nullptr], "Could not install the ReMasked HUD.");
            installedMods = true;
        } else {
            for (NSDictionary* item in outputs) {
                NSString* relative = item[@"output"];
                NSURL* target = [mods URLByAppendingPathComponent:relative];
                if ([files fileExistsAtPath:target.path]) continue;
                Write(Read([stagedMods URLByAppendingPathComponent:relative]), target);
            }
        }
        if (destination)
            Require([files moveItemAtURL:stagedROM toURL:destination error:nullptr], "Could not install the verified cartridge.");
    } catch (const std::exception& failure) {
        if (installedMods) [files removeItemAtURL:mods error:nullptr];
        error = [NSString stringWithUTF8String:failure.what()];
    }
    if (access) [input stopAccessingSecurityScopedResource];
    [files removeItemAtURL:stage error:nullptr];
    return error;
}

extern "C" void remasked_decode_tracker(uint8_t*,uint8_t*);
NSData* ReMaskedTrackerPixels(NSURL* cartridge) {
    try {
        NSData* rom=Read(cartridge);
        const auto* p=static_cast<const uint8_t*>(rom.bytes);
        auto word=[&](uint64_t offset) {
            Require(offset <= rom.length && rom.length-offset >= 4,"Truncated cartridge.");
            return Number(p+offset,4);
        };
        const uint64_t part=word(0x120)*512;
        const uint64_t fs=part+word(part+0x1b0)*512, size=word(part+0x1b4)*512;
        Require(size>=4096 && fs<=rom.length && size<=rom.length-fs,"Invalid RomFS.");
        NSString* key=@"original/romfs/layout/Joker.Main.gar";
        NSData* gar=ReadRomDirectory(p+fs,size,@{key:@YES})[key];
        const auto* g=static_cast<const uint8_t*>(gar.bytes);
        auto num=[&](uint64_t off,unsigned n) {
            Require(off<=gar.length && n<=gar.length-off,"Invalid layout.");
            return Number(g+off,n);
        };
        Require(gar.length>=24 && !memcmp(g,"GAR\x02",4),"Unsupported layout.");
        const auto meta=num(16,4), offsets=num(20,4), count=num(10,2);
        for(unsigned i=0;i<count;++i) {
            const auto entry=meta+12*i, name=num(entry+8,4);
            Require(name<gar.length,"Invalid texture name.");
            const char* begin=reinterpret_cast<const char*>(g+name);
            const char* end=static_cast<const char*>(memchr(begin,0,gar.length-name));
            Require(end!=nullptr,"Invalid texture name.");
            if(!std::string_view(begin,end-begin).ends_with("icon_item_menu00.ctxb")) continue;
            const auto off=num(offsets+4*i,4), length=num(entry,4);
            Require(length==72+512*512 && off<=gar.length && length<=gar.length-off &&
                num(off+44,2)==512 && num(off+46,2)==512 && num(off+48,2)==0x675b,"Invalid atlas.");
            NSMutableData* raw=[[NSData dataWithBytes:g+off+72 length:length-72] mutableCopy];
            NSMutableData* rgba=[NSMutableData dataWithLength:512*512*4];
            remasked_decode_tracker((uint8_t*)raw.mutableBytes,(uint8_t*)rgba.mutableBytes);
            return rgba;
        }
    } catch(const std::exception&) {}
    return nil;
}

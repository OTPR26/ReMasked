// Apple host-side save transaction. Settings pauses emulation before creating a session.
#pragma once
#include <algorithm>
#include <array>
#include <vector>
#import <Foundation/Foundation.h>

extern "C" bool remasked_save_snapshot(uint8_t*, size_t);
extern "C" bool remasked_save_apply(const uint8_t*, const uint8_t*, size_t);

#include "../../mm3d/save_tools.h"
extern "C" bool remasked_save_bookmark(int);
namespace AppleSave {
using namespace MM3D::SaveTools;
struct Session {
    bool bookmark(int action) { return remasked_save_bookmark(action); }
    NSURL* folder;
    bool live;
    int slot = 0;
    Bytes original, draft;
    Session(NSURL* folder, bool live) : folder(folder), live(live) {
        load(0);
    }
    NSURL* file() const {
        return [folder URLByAppendingPathComponent:[NSString stringWithFormat:@"save%d.bin", slot]];
    }
    bool checkpoint() const {
        return !live &&
               [NSFileManager.defaultManager
                   fileExistsAtPath:[folder URLByAppendingPathComponent:
                                                [NSString
                                                    stringWithFormat:@"dekui-classic/slot-%d.dkcs",
                                                                     slot]]
                                        .path];
    }
    void load(int n) {
        slot = n;
        original.clear();
        if (live) {
            original.resize(LiveSnapshotSize);
            if (remasked_save_snapshot(original.data(), original.size()))
                slot = original.back();
            else
                original.clear();
        } else {
            NSData* data = [NSData dataWithContentsOfURL:file()];
            if (data.length == 0x13618) {
                const auto* p = static_cast<const uint8_t*>(data.bytes);
                original.assign(p, p + data.length);
                if (memcmp(p, "MJR\x08", 4) || word(original, 0x1a88) != checksum(original) ||
                    word(original, 0x13a) < 48 || word(original, 0x13a) > 320)
                    original.clear();
            }
        }
        draft = original;
    }
    bool writable() const {
        return !draft.empty() && !checkpoint();
    }
    Menu::WriteResult edit(std::function<void(Bytes&)> change) {
        if (!writable())
            return {"Load a supported file to edit it.", true};
        change(draft);
        if (live) {
            if (!remasked_save_apply(original.data(), draft.data(), draft.size())) {
                load(slot);
                return {"The active file changed. Your edit could not be applied.", true};
            }
            original = draft;
        }
        return {};
    }
    bool commit() {
        if (live || !writable() || draft == original)
            return false;
        NSData* baseline = [NSData dataWithBytes:original.data() length:original.size()];
        Bytes out = draft;
        put(out, 0x1a88, checksum(out));
        NSData* replacement = [NSData dataWithBytes:out.data() length:out.size()];
        __block BOOL saved = NO;
        NSFileCoordinator* coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
        [coordinator coordinateWritingItemAtURL:file()
                                        options:NSFileCoordinatorWritingForReplacing
                                          error:nil
                                     byAccessor:^(NSURL* url) {
                                       if (!checkpoint() &&
                                           [[NSData dataWithContentsOfURL:url] isEqual:baseline])
                                           saved = [replacement writeToURL:url
                                                                   options:NSDataWritingAtomic
                                                                     error:nil];
                                     }];
        if (saved)
            original = draft = std::move(out);
        return saved;
    }
};
} // namespace AppleSave


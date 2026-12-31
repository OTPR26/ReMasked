// SPDX-License-Identifier: GPL-2.0-or-later
#include "oot3d_menu_model.h"
#import <Foundation/Foundation.h>
namespace Menu = Oot3dNativeGame::Menu;
#include "AppleSaveTools.h"
#include <cassert>
static std::vector<uint8_t> guest;
extern "C" bool remasked_save_snapshot(uint8_t *b, size_t length) {
  std::copy(guest.begin(), guest.end(), b);
  return length == guest.size();
}
extern "C" bool remasked_save_apply(const uint8_t *b, const uint8_t *d,
                                    size_t n) {
  if (memcmp(b, guest.data(), n))
    return false;
  guest.assign(d, d + n);
  return true;
}
extern "C" bool remasked_save_bookmark(int) { return false; }
int main() {
  @autoreleasepool {
    NSString *dir = [NSTemporaryDirectory()
        stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    assert([NSFileManager.defaultManager createDirectoryAtPath:dir
                                   withIntermediateDirectories:YES
                                                    attributes:nil
                                                         error:nullptr]);
    AppleSave::Bytes fixture(0x13618, 0);
    memcpy(fixture.data(), "MJR\x08", 4);
    AppleSave::put(fixture, 0x13a, 48);
    std::fill_n(fixture.begin() + 0x17c, 24, 255);
    AppleSave::put(fixture, 0x1a88, AppleSave::checksum(fixture));
    assert([[NSData dataWithBytes:fixture.data() length:fixture.size()]
        writeToFile:[dir stringByAppendingPathComponent:@"save1.bin"]
         atomically:YES]);
    auto disk = std::make_shared<AppleSave::Session>(
        [NSURL fileURLWithPath:dir], false);
    disk->load(1);
    assert(disk->writable());
    guest.assign(disk->original.begin(), disk->original.begin() + 0x1214);
    guest.push_back(1);
    for (auto e : AppleSave::items)
      AppleSave::setOwned(guest, 0x17c, e.id, e.id, true);
    auto live = std::make_shared<AppleSave::Session>(disk->folder, true);
    Menu::Tab e{"Editor", {}}, p{"Progress", {}};
    AppleSave::populate(e, p, live, [] {}, [] { return false; });
    auto get = [](auto &tab, const char *name) -> Menu::Row & {
      return *std::find_if(tab.Rows.begin(), tab.Rows.end(),
                           [&](auto &row) { return row.Key == name; });
    };
    auto &report = get(p, "Inventory");
    auto &fire = get(e, "Fire Arrow");
    assert(report.Report().size() == 16); // Summary plus the full 15-item list.
        assert(get(p, "Masks").Report().size() == 25);
        assert(live->slot == 1 && report.Report()[0].value == "15 / 15");
    assert(!fire.Write(0).Error && report.Report()[0].value == "14 / 15");
    assert(!fire.Write(1).Error && report.Report()[0].value == "15 / 15");
    auto orig = disk->original;
    assert(!disk->edit([](auto &d) { AppleSave::put(d, 0x140, 17); }).Error);
    NSURL *cp =
        [disk->folder URLByAppendingPathComponent:@"dekui-classic/slot-1.dkcs"];
    [NSFileManager.defaultManager
               createDirectoryAtURL:cp.URLByDeletingLastPathComponent
        withIntermediateDirectories:YES
                         attributes:nil
                              error:nullptr];
    assert([[NSData data] writeToURL:cp atomically:YES]);
    assert(!disk->commit());
    [NSFileManager.defaultManager removeItemAtURL:cp error:nullptr];
    NSData *changed = [NSData data];
    assert([changed writeToURL:disk->file() atomically:YES]);
    assert(!disk->commit());
    assert([[NSData dataWithBytes:orig.data()
                           length:orig.size()] writeToURL:disk->file()
                                               atomically:YES]);
    assert(disk->commit());
    disk->load(1);
    assert(disk->writable() && AppleSave::word(disk->original, 0x140) == 17);
    assert([NSFileManager.defaultManager removeItemAtPath:dir error:nullptr]);
    puts("File 2 live 15/15 -> 14/15 -> 15/15; disk CRC, stale-file rejection "
         "and Classic checkpoint rejection passed.");
  }
}

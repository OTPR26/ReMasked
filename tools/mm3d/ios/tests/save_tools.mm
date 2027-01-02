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
    assert(AppleSave::setPlayerName(fixture, "Link"));
    for (int i = 0; i < 5; ++i) fixture[AppleSave::BombersOffset + i] = static_cast<uint8_t>(i + 1);
    std::fill_n(fixture.begin() + 0x17c, 24, 255);
    AppleSave::put(fixture, 0x1a88, AppleSave::checksum(fixture));
    assert([[NSData dataWithBytes:fixture.data() length:fixture.size()]
        writeToFile:[dir stringByAppendingPathComponent:@"save1.bin"]
         atomically:YES]);
    auto disk = std::make_shared<AppleSave::Session>(
        [NSURL fileURLWithPath:dir], false);
    disk->load(1);
    assert(disk->writable());
    guest.assign(disk->original.begin(), disk->original.begin() + AppleSave::LiveSize);
    guest.push_back(1);
    for (auto e : AppleSave::items)
      AppleSave::setOwned(guest, 0x17c, e.id, e.id, true);
    auto live = std::make_shared<AppleSave::Session>(disk->folder, true);
    Menu::Tab e{"Editor", {}}, p{"Progress", {}};
    std::string pendingInput;
    AppleSave::populate(
        e, p, live, [] {}, [] { return false; },
        [&](AppleSave::TextPrompt prompt) {
          assert(prompt.validate(pendingInput));
          assert(!prompt.commit(pendingInput).Error);
        });
    auto get = [](auto &tab, const char *name) -> Menu::Row & {
      return *std::find_if(tab.Rows.begin(), tab.Rows.end(),
                           [&](auto &row) { return row.Key == name; });
    };
    for (const std::string &bad :
         {std::string(""), std::string(" "), std::string("123456789"),
          std::string("a\0b", 3), std::string("\xf0\x9f\x98\x80")})
      assert(!AppleSave::validPlayerName(bad));
    for (const std::string &bad :
         {std::string("1234"), std::string("123456"), std::string("11234"),
          std::string("01234"), std::string("abcde")})
      assert(!AppleSave::validBombersCode(bad));
    auto &nameRow = get(e, "Player name");
    auto &bombersRow = get(e, "Bombers\xe2\x80\x99 code");
    assert(nameRow.DynamicText() == "Link" && bombersRow.DynamicText() == "12345");
    pendingInput = "T\xc3\xa9rmina8";
    assert(!nameRow.Activate().Error && nameRow.DynamicText() == "T\xc3\xa9rmina8");
    pendingInput = "Z";
    assert(!nameRow.Activate().Error && nameRow.DynamicText() == "Z");
    for (int i = AppleSave::NameOffset + 2; i < AppleSave::NameOffset + AppleSave::NameLength * 2; ++i)
      assert(guest[i] == 0);
    pendingInput = "54321";
    assert(!bombersRow.Activate().Error && bombersRow.DynamicText() == "54321");
    assert(AppleSave::bombersCode(guest) == "54321");
    auto &report = get(p, "Inventory");
    auto &fire = get(e, "Fire Arrow");
    assert(report.Report().size() == 16); // Summary plus the full 15-item list.
        assert(get(p, "Masks").Report().size() == 25);
        assert(live->slot == 1 && report.Report()[0].value == "15 / 15");
    assert(!fire.Write(0).Error && report.Report()[0].value == "14 / 15");
    assert(!fire.Write(1).Error && report.Report()[0].value == "15 / 15");
    auto orig = disk->original;
    assert(!disk->edit([](auto &d) {
      AppleSave::put(d, 0x140, 17);
      assert(AppleSave::setPlayerName(d, "T\xc3\xa9rmina8"));
      assert(AppleSave::setBombersCode(d, "54321"));
    }).Error);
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
    assert(AppleSave::playerName(disk->original) == "T\xc3\xa9rmina8");
    assert(AppleSave::bombersCode(disk->original) == "54321");
    for (size_t i = 0; i < orig.size(); ++i) {
      if ((i >= 0x128 && i < 0x138) || (i >= 0x140 && i < 0x142) ||
          (i >= 0x138f && i < 0x1394) || i == 0x1a88 || i == 0x1a89)
        continue;
      assert(orig[i] == disk->original[i]);
    }
    assert([NSFileManager.defaultManager removeItemAtPath:dir error:nullptr]);
    puts("File 2 live 15/15 -> 14/15 -> 15/15; disk CRC, stale-file rejection "
         "and Classic checkpoint rejection passed.");
  }
}

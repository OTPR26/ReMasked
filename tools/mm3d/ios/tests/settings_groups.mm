// SPDX-License-Identifier: GPL-2.0-or-later
// Run with Mac Catalyst to exercise the UIKit panel and controller inputs together.
#import "SettingsPanel.mm"
#include <cassert>
NSData* ReMaskedTrackerPixels(NSURL*) { return nil; }
int main() { @autoreleasepool {
    int value=0;
    Menu::Row controls; controls.Key="Inventory & bottles"; controls.Kind=Menu::RowKind::Action;
    Menu::Row toggle; toggle.Key="Fire Arrow"; toggle.Read=[&]{ return int(value); };
    toggle.Write=[&](int n){value=n;return Menu::WriteResult{};};
    Menu::Row choice; choice.Key="Bottle 1"; choice.Kind=Menu::RowKind::Choice; choice.Choices={"Empty bottle","Fairy"};
    choice.Read=[&]{return int(value);}; choice.Write=toggle.Write;
    controls.Children={toggle,choice};
    Menu::Row report;report.Key="Inventory";report.Kind=Menu::RowKind::Action;
    report.Report=[] {std::vector<Menu::ReportLine> lines;for(int i=0;i<24;++i) lines.push_back({std::to_string(i),"MISSING",-1});return lines;};
    Menu::Document doc;doc.Tabs={{"Editor",{controls}},{"Progress",{report}}};
    auto* panel=[[ReMaskedSettingsPanel alloc] initWithDocument:std::move(doc) input:[]{return std::optional<Menu::Input>{};} inGame:YES close:^{}];
    panel.view.frame=CGRectMake(0,0,900,400);
    [panel switchToTab:0]; [panel.view layoutIfNeeded];
    Menu::Input in;
    [panel handleSectionInput:in time:1 confirm:true back:false right:false];
    [panel handleSectionInput:in time:2 confirm:true back:false right:false];
    assert(value==1 && [panel.categories numberOfRowsInSection:0]==1);
    in.Down=true;
    [panel handleSectionInput:in time:3 confirm:false back:false right:false]; in.Down=false;
    [panel handleSectionInput:in time:4 confirm:true back:false right:false];
    assert([panel.view viewWithTag:20001]);
    [panel handleBackAction];
    assert(![panel.view viewWithTag:20001]);
    [panel handleBackAction];assert([panel.detailTitle.text isEqual:@"Inventory & bottles"]);
    [panel switchToTab:1];[panel handleSectionInput:in time:5 confirm:true back:false right:false];
    in.Down=true;
    for(int i=0;i<24;++i) [panel handleSectionInput:in time:6+i confirm:false back:false right:false];
    assert([panel.detailStack viewWithTag:10023] && panel.detailScroll.contentOffset.y>0);
    puts("UIKit passed: anchored sections, live toggle, dropdown open and B close, B to section, full scrolling checklist.");
} }

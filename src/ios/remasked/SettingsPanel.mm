// SPDX-License-Identifier: GPL-2.0-or-later
#import "SettingsPanel.h"
#include <TargetConditionals.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace Menu = Oot3dNativeGame::Menu;

static UIColor* Accent() { return [UIColor colorWithRed:185/255.0 green:125/255.0 blue:242/255.0 alpha:1]; }
static UIColor* Surface() { return [UIColor colorWithRed:(TARGET_OS_TV ? 8 : 16)/255.0 green:(TARGET_OS_TV ? 7 : 13)/255.0 blue:(TARGET_OS_TV ? 13 : 23)/255.0 alpha:1]; }
static UIColor* Control() { return TARGET_OS_TV ? Surface() : [UIColor colorWithRed:36/255.0 green:28/255.0 blue:48/255.0 alpha:1]; }
static UIColor* Selected() { return TARGET_OS_TV ? [Accent() colorWithAlphaComponent:.26] : [UIColor colorWithRed:61/255.0 green:20/255.0 blue:105/255.0 alpha:1]; }
static UIColor* Focused() { return [UIColor colorWithRed:74/255.0 green:31/255.0 blue:117/255.0 alpha:1]; }
static UIColor* Muted() { return [UIColor colorWithRed:176/255.0 green:166/255.0 blue:189/255.0 alpha:1]; }
static NSString* Text(const std::string& text) { return [NSString stringWithUTF8String:text.c_str()]; }
static CGFloat MenuScale() {
    NSNumber* value = [NSUserDefaults.standardUserDefaults objectForKey:@"ReMasked.Azahar.MenuScale"];
    return value ? std::clamp(value.doubleValue / 100.0, .50, 1.25) : 1;
}
static UIFont* Font(CGFloat size, bool bold = false) {
    size *= MenuScale() * (TARGET_OS_TV ? 1.8 : 1.);
    return [UIFont fontWithName:bold ? @"FiraSans-Bold" : @"FiraSans-Regular" size:size]
        ?: [UIFont systemFontOfSize:size weight:bold ? UIFontWeightBold : UIFontWeightRegular];
}

@interface ReMaskedSettingsPanel () <UITableViewDataSource, UITableViewDelegate> {
    std::unique_ptr<Menu::Model> _model;
    std::function<std::optional<Menu::Input>()> _input;
    std::function<bool()> _controllerClose;
    bool _controllerCloseHeld;
    void (^_close)(void);
    double _lastInputTime;
    bool _controllerFocus;
    bool _inGame;
    bool _leftHeld, _confirmHeld, _backHeld, _editingNumber;
    bool _suppressConfirm, _suppressBack;
}
@property(nonatomic,strong) UITableView* categories;
@property(nonatomic,strong) UITableView* rows;
@property(nonatomic,strong) UILabel* titleLabel;
@property(nonatomic,strong) UIView* contentPanel;
@property(nonatomic,strong) UILabel* categoryTitle;
@property(nonatomic,strong) UIButton* back;
#if TARGET_OS_TV
@property(nonatomic,strong) UILabel* optionTitle;
@property(nonatomic,strong) UILabel* optionValue;
@property(nonatomic,strong) UILabel* optionHelp;
@property(nonatomic,strong) UIStackView* optionImages;
@property(nonatomic,strong) UILabel* footer;
#endif
@property(nonatomic,strong) CADisplayLink* inputDisplayLink;
@end

@implementation ReMaskedSettingsPanel
- (void)setControllerCloseBinding:(std::function<bool()>)binding initiallyHeld:(BOOL)held {
    _controllerClose = std::move(binding);
    _controllerCloseHeld = held;
}

- (instancetype)initWithDocument:(Menu::Document)document
                           input:(std::function<std::optional<Menu::Input>()>)input
                          inGame:(BOOL)inGame
                           close:(void (^)(void))close {
    if ((self = [super init])) {
        _model = std::make_unique<Menu::Model>(std::move(document));
        _input = std::move(input);
        _inGame = inGame;
        _close = [close copy];
    }
    return self;
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    _lastInputTime = 0;
    if (!self.inputDisplayLink && _input) {
        self.inputDisplayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(updateController:)];
        [self.inputDisplayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
}

- (void)viewDidDisappear:(BOOL)animated {
    [super viewDidDisappear:animated];
    [self stopControllerInput];
}

- (void)stopControllerInput {
    [self.inputDisplayLink invalidate];
    self.inputDisplayLink = nil;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = [UIColor colorWithRed:8/255.0 green:7/255.0 blue:13/255.0 alpha:1];
    self.view.tintColor = Accent();
    self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    self.titleLabel = [UILabel new];
    self.titleLabel.adjustsFontSizeToFitWidth = YES;
    self.titleLabel.minimumScaleFactor = .65;
    [self.view addSubview:self.titleLabel];
    self.back = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.back setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
    self.back.backgroundColor = Control();
    self.back.layer.cornerRadius = 4;
    [self.back addTarget:self action:@selector(goBack) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:self.back];

    self.categories = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
    self.rows = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
    for (UITableView* table in @[self.categories, self.rows]) {
        table.dataSource = self;
        table.delegate = self;
        table.backgroundColor = Surface();
#if !TARGET_OS_TV
        table.separatorColor = Surface();
#endif
        table.separatorInset = UIEdgeInsetsZero;
        table.estimatedRowHeight = TARGET_OS_TV ? 89 : 57;
        table.rowHeight = UITableViewAutomaticDimension;
#if TARGET_OS_TV
        // Stable row geometry lets the controller reveal the full focus
        // rectangle, including when the table is reloaded while scrolling.
        table.estimatedRowHeight = 0;
        table.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
        table.contentInset = UIEdgeInsetsMake(16, 0, 32, 0);
#endif
        table.layer.cornerRadius = 5;
    }
#if !TARGET_OS_TV
    self.categories.separatorStyle = UITableViewCellSeparatorStyleNone;
#endif
    [self.view addSubview:self.categories];
    self.contentPanel = [UIView new];
    self.contentPanel.backgroundColor = Surface();
    self.contentPanel.layer.cornerRadius = 5;
    [self.view addSubview:self.contentPanel];
    self.categoryTitle = [UILabel new];
    self.categoryTitle.textColor = Accent();
    self.categoryTitle.adjustsFontSizeToFitWidth = YES;
    self.categoryTitle.minimumScaleFactor = .65;
    [self.contentPanel addSubview:self.categoryTitle];
    [self.contentPanel addSubview:self.rows];
#if TARGET_OS_TV
    // The shared controller model owns focus on TV. UIKit's independent
    // focus and selection never paint a second active row.
    self.back.hidden = YES;
    self.categories.allowsSelection = self.rows.allowsSelection = NO;
    self.optionTitle = [UILabel new];
    self.optionValue = [UILabel new];
    self.optionHelp = [UILabel new];
    self.footer = [UILabel new];
    for (UILabel* label in @[self.optionTitle, self.optionValue, self.optionHelp, self.footer]) {
        label.numberOfLines = 0;
        [self.view addSubview:label];
    }
    self.optionImages = [UIStackView new];
    self.optionImages.axis = UILayoutConstraintAxisVertical;
    self.optionImages.distribution = UIStackViewDistributionFillEqually;
    self.optionImages.spacing = 10;
    [self.view addSubview:self.optionImages];
    _controllerFocus = true;
#endif
    _model->Open();
    _model->FocusCategories();
    [self refreshAppearance];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    const CGRect safe = UIEdgeInsetsInsetRect(self.view.bounds, self.view.safeAreaInsets);
    const CGFloat x = CGRectGetMinX(safe), y = CGRectGetMinY(safe), width = CGRectGetWidth(safe);
#if TARGET_OS_TV
    const CGFloat sidebar = std::clamp(width * .20, 214.0, 378.0);
    const CGFloat height = std::max(0.0, CGRectGetHeight(safe) - 178);
    self.titleLabel.frame = CGRectMake(x + 24, y + 8, width - 210, 76);
    self.back.frame = CGRectMake(x + width - 155, y + 18, 137, 54);
    self.categories.frame = CGRectMake(x + 16, y + 94, sidebar, height);
    const CGFloat panelWidth = std::max(0.0, (width - sidebar - 84) * .58);
    self.contentPanel.frame = CGRectMake(x + sidebar + 36, y + 94, panelWidth, height);
    self.categoryTitle.frame = CGRectMake(24, 6, std::max(0.0, panelWidth - 48), 64);
    self.rows.frame = CGRectMake(12, 74, std::max(0.0, panelWidth - 24), std::max(0.0, height - 86));
    const CGFloat detailX = CGRectGetMaxX(self.contentPanel.frame) + 28;
    const CGFloat detailWidth = std::max(0.0, CGRectGetMaxX(safe) - detailX - 18);
    self.optionTitle.frame = CGRectMake(detailX, y + 96, detailWidth, 68);
    self.optionValue.frame = CGRectMake(detailX, y + 172, detailWidth, 64);
    self.optionHelp.frame = CGRectMake(detailX, y + 244, detailWidth, 148);
    self.optionImages.frame = CGRectMake(detailX, y + 172, detailWidth, std::max(0.0, height - 92));
    self.footer.frame = CGRectMake(x + 24, y + CGRectGetHeight(safe) - 65, width - 48, 48);
    [self revealTVFocus];
#else
    const bool landscape = width > CGRectGetHeight(safe);
    const CGFloat sidebar = landscape ? std::clamp(width * .27, 110.0, 186.0)
                                     : std::clamp(width * .29, 90.0, 125.0);
    const CGFloat height = std::max(0.0, CGRectGetHeight(safe)-66);
    self.titleLabel.frame = CGRectMake(x + 16, y + 5, width - 105, 44);
    self.back.frame = CGRectMake(x + width - 90, y + 9, 82, 36);
    self.categories.frame = CGRectMake(x + 8, y + 54, sidebar, height);
    const CGFloat panelWidth = std::max(0.0, width - sidebar - 24);
    self.contentPanel.frame = CGRectMake(x + sidebar + 16, y + 54, panelWidth, height);
    self.categoryTitle.frame = CGRectMake(20, 3, std::max(0.0, panelWidth - 36), 35);
    self.rows.frame = CGRectMake(8, 41, std::max(0.0, panelWidth - 16), std::max(0.0, height - 46));
#endif
}

- (void)closePanel {
    [self stopControllerInput];
    [self dismissViewControllerAnimated:NO completion:_close];
}

- (void)goBack {
    if (_model->FocusPane() != Menu::Pane::Choices) {
        [self closePanel];
        return;
    }
    _model->SelectRow(_model->RowIndex());
    [self refreshAppearance];
    [self updateRowFocus:YES];
}

- (void)paintControllerFocus:(UITableViewCell*)cell at:(NSIndexPath*)index {
    const auto pane = _model->FocusPane();
    const auto focused = pane == Menu::Pane::Choices ? _model->ChoiceIndex() : _model->RowIndex();
    bool highlighted = _controllerFocus && pane != Menu::Pane::Categories && index.row == NSInteger(focused);
    const auto& rows = _model->Doc().Tabs[_model->TabIndex()].Rows;
    const bool plain = pane != Menu::Pane::Choices &&
        (rows[index.row].Kind == Menu::RowKind::Heading || rows[index.row].Kind == Menu::RowKind::Info);
#if TARGET_OS_TV
    if (pane == Menu::Pane::Choices && !_model->FocusedRow()->ChoiceImages.empty()) highlighted = false;
    cell.backgroundColor = highlighted ? Selected() : (plain ? Surface() : Control());
    cell.layer.borderWidth = highlighted ? 2 : 0;
    cell.layer.borderColor = Accent().CGColor;
#else
    cell.backgroundColor = highlighted ? (_editingNumber ? Focused() : Selected()) :
        (plain ? Surface() : Control());
#endif
}

- (void)updateRowFocus:(BOOL)scroll {
    const bool categoriesFocused = _controllerFocus && _model->FocusPane() == Menu::Pane::Categories;
#if TARGET_OS_TV
    if (scroll) [self revealTVFocus];
    for (NSIndexPath* index in self.categories.indexPathsForVisibleRows) {
        UITableViewCell* cell = [self.categories cellForRowAtIndexPath:index];
        const bool selected = index.row == NSInteger(_model->TabIndex());
        const bool active = selected && categoriesFocused;
        cell.backgroundColor = active ? Selected() : Surface();
        cell.layer.borderWidth = active ? 2 : 0;
        cell.layer.borderColor = Accent().CGColor;
        cell.textLabel.textColor = selected ? Accent() : UIColor.whiteColor;
    }
    [self refreshTVDetails];
#else
    for (UITableViewCell* cell in self.categories.visibleCells)
        cell.selectedBackgroundView.backgroundColor = categoriesFocused ? Focused() : Selected();
#endif
    for (NSIndexPath* index in self.rows.indexPathsForVisibleRows)
        [self paintControllerFocus:[self.rows cellForRowAtIndexPath:index] at:index];
#if !TARGET_OS_TV
    if (!scroll || categoriesFocused) return;
    const auto index = _model->FocusPane() == Menu::Pane::Choices ? _model->ChoiceIndex() : _model->RowIndex();
    if (index < std::size_t([self.rows numberOfRowsInSection:0]))
        [self.rows scrollToRowAtIndexPath:[NSIndexPath indexPathForRow:index inSection:0]
                        atScrollPosition:UITableViewScrollPositionNone animated:NO];
#endif
}

- (void)updateController:(CADisplayLink*)sender {
    const double elapsed = _lastInputTime ? std::min(sender.timestamp - _lastInputTime, .1) : 0;
    _lastInputTime = sender.timestamp;
    if (self.presentedViewController || UIApplication.sharedApplication.applicationState != UIApplicationStateActive)
        return;
    if (_controllerClose) {
        const bool pressed = _controllerClose();
        if (pressed && !_controllerCloseHeld) {
            [self closePanel];
            return;
        }
        _controllerCloseHeld = pressed;
    }
    const auto connected = _input();
    Menu::Input held = connected.value_or(Menu::Input{});
    const bool interacting = held.Up || held.Down || held.Left || held.Right ||
        held.Confirm || held.Back || held.TabPrevious || held.TabNext;
    const bool previouslyFocused = _controllerFocus;
    _controllerFocus = TARGET_OS_TV || (connected && (interacting || _controllerFocus));
    const auto tab = _model->TabIndex(), row = _model->RowIndex(), choice = _model->ChoiceIndex();
    const auto pane = _model->FocusPane();
    const int value = _model->FocusedRow() ? _model->FocusedRow()->Value : 0;
    const auto status = _model->Status();
    const bool wasEditingNumber = _editingNumber;
    const bool confirmPressed = held.Confirm && !_confirmHeld;
    const bool backPressed = held.Back && !_backHeld;
    const bool leftPressed = held.Left && !_leftHeld;
    _confirmHeld = held.Confirm;
    _backHeld = held.Back;
    _leftHeld = held.Left;
    _suppressConfirm &= held.Confirm;
    _suppressBack &= held.Back;
    if (_suppressConfirm) held.Confirm = false;
    if (_suppressBack) held.Back = false;
    if (!connected || held.TabPrevious || held.TabNext) _editingNumber = false;
    if (pane == Menu::Pane::Rows) {
        const Menu::Row* selected = _model->FocusedRow();
        if (_editingNumber) {
            if (confirmPressed || backPressed) {
                _editingNumber = false;
                _suppressConfirm = confirmPressed;
                _suppressBack = backPressed;
            }
            held.Up = held.Down = held.Confirm = held.Back = false;
            if (!_editingNumber) held.Left = held.Right = false;
        } else if (confirmPressed && selected && selected->Enabled && selected->Kind == Menu::RowKind::Number) {
            _editingNumber = true;
            held.Confirm = false;
        } else {
            if (leftPressed) _model->FocusCategories();
            held.Left = held.Right = false;
        }
    }
    _model->Update(held, elapsed);
    if (!_model->IsOpen()) {
        [self closePanel];
        return;
    }
    const bool tabChanged = tab != _model->TabIndex();
    const bool paneChanged = pane != _model->FocusPane();
    const bool focusChanged = row != _model->RowIndex() || choice != _model->ChoiceIndex();
    if (tabChanged || paneChanged || status != _model->Status() ||
        (_model->FocusedRow() && value != _model->FocusedRow()->Value))
        [self refreshAppearance];
#if !TARGET_OS_TV
    if (tabChanged) {
        [self.categories scrollToRowAtIndexPath:[NSIndexPath indexPathForRow:_model->TabIndex() inSection:0]
                              atScrollPosition:UITableViewScrollPositionNone animated:NO];
    }
#endif
    if (focusChanged || tabChanged || paneChanged || previouslyFocused != _controllerFocus ||
        wasEditingNumber != _editingNumber)
        [self updateRowFocus:YES];
    if (_model->StatusIsError() && !self.presentedViewController) {
        [self showError:Text(_model->Status())];
        _model->SetStatus({}, false);
    }
}

- (NSInteger)tableView:(UITableView*)table numberOfRowsInSection:(NSInteger)section {
    const auto& document = _model->Doc();
    if (table == self.rows && _model->FocusPane() == Menu::Pane::Choices)
        return _model->FocusedRow()->Choices.size();
    return table == self.categories ? document.Tabs.size() : document.Tabs[_model->TabIndex()].Rows.size();
}

#if TARGET_OS_TV
- (BOOL)tableView:(UITableView*)table canFocusRowAtIndexPath:(NSIndexPath*)index {
    return NO;
}

- (CGFloat)tableView:(UITableView*)table heightForRowAtIndexPath:(NSIndexPath*)index {
    if (table == self.categories) return 72 * MenuScale();
    if (_model->FocusPane() == Menu::Pane::Choices) return 72 * MenuScale();
    const auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index.row];
    if (row.Kind == Menu::RowKind::Heading) return 54 * MenuScale();
    if (row.Kind == Menu::RowKind::Info) return 115 * MenuScale();
    return 82 * MenuScale();
}

- (void)revealTVRow:(NSUInteger)index inTable:(UITableView*)table {
    if (index >= std::size_t([table numberOfRowsInSection:0]) || CGRectIsEmpty(table.bounds)) return;
    [table layoutIfNeeded];
    const CGRect row = [table rectForRowAtIndexPath:[NSIndexPath indexPathForRow:index inSection:0]];
    const UIEdgeInsets insets = table.adjustedContentInset;
    const CGFloat top = table.contentOffset.y + insets.top;
    const CGFloat bottom = table.contentOffset.y + CGRectGetHeight(table.bounds) - insets.bottom;
    const CGFloat desired = CGRectGetMinY(row) < top ? CGRectGetMinY(row) - insets.top
        : CGRectGetMaxY(row) > bottom ? CGRectGetMaxY(row) + insets.bottom - CGRectGetHeight(table.bounds)
        : table.contentOffset.y;
    const CGFloat minimum = -insets.top;
    const CGFloat maximum = std::max(minimum, table.contentSize.height + insets.bottom - CGRectGetHeight(table.bounds));
    const CGFloat offset = std::clamp(desired, minimum, maximum);
    if (offset != table.contentOffset.y)
        [table setContentOffset:CGPointMake(table.contentOffset.x, offset) animated:NO];
}

- (void)revealTVFocus {
    [self revealTVRow:_model->TabIndex() inTable:self.categories];
    const auto pane = _model->FocusPane();
    if (pane != Menu::Pane::Categories) {
        [self revealTVRow:pane == Menu::Pane::Choices ? _model->ChoiceIndex() : _model->RowIndex()
                  inTable:self.rows];
    }
}

- (void)showTVChoiceImages:(const Menu::Row*)row choosing:(BOOL)choosing {
    for (UIView* view in self.optionImages.arrangedSubviews) [view removeFromSuperview];
    if (!row || row->ChoiceImages.empty()) return;
    UIStackView* pair;
    for (std::size_t i = 0; i < row->ChoiceImages.size(); ++i) {
        if (i % 2 == 0) {
            pair = [UIStackView new];
            pair.distribution = UIStackViewDistributionFillEqually;
            pair.spacing = 10;
            [self.optionImages addArrangedSubview:pair];
        }
        const bool active = choosing && _model->ChoiceIndex() == i;
        const bool selected = row->Value == int(i);
        UIImageView* image = [[UIImageView alloc] initWithImage:[UIImage imageNamed:Text(row->ChoiceImages[i])]];
        image.contentMode = UIViewContentModeScaleAspectFit;
        image.clipsToBounds = YES;
        [image setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisVertical];
        [image setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
        UILabel* name = [UILabel new];
        name.text = [Text(row->Choices[i]) stringByAppendingString:selected ? @" ✓" : @""];
        name.font = Font(12, true);
        name.textAlignment = NSTextAlignmentCenter;
        name.textColor = selected ? Accent() : UIColor.whiteColor;
        name.adjustsFontSizeToFitWidth = YES;
        UIStackView* tile = [[UIStackView alloc] initWithArrangedSubviews:@[image, name]];
        tile.axis = UILayoutConstraintAxisVertical;
        tile.spacing = 4;
        tile.layoutMarginsRelativeArrangement = YES;
        tile.layoutMargins = UIEdgeInsetsMake(6, 8, 6, 8);
        tile.layer.cornerRadius = 6;
        tile.layer.borderWidth = active ? 2 : 0;
        tile.layer.borderColor = Accent().CGColor;
        tile.backgroundColor = active ? Selected() : Surface();
        [pair addArrangedSubview:tile];
    }
    if (row->ChoiceImages.size() % 2 != 0) [pair addArrangedSubview:[UIView new]];
}

- (void)refreshTVDetails {
    const auto pane = _model->FocusPane();
    const auto* row = _model->FocusedRow();
    self.optionTitle.font = Font(18, true);
    self.optionTitle.textColor = UIColor.whiteColor;
    self.optionValue.font = Font(16, true);
    self.optionValue.textColor = Accent();
    self.optionHelp.font = Font(14);
    self.optionHelp.textColor = Muted();
    self.footer.font = Font(13, true);
    self.footer.textColor = Muted();
    [self showTVChoiceImages:pane == Menu::Pane::Categories ? nullptr : row
                   choosing:pane == Menu::Pane::Choices];
    if (pane == Menu::Pane::Categories || !row) {
        self.optionTitle.text = Text(_model->Doc().Tabs[_model->TabIndex()].Title);
        self.optionValue.text = nil;
        self.optionHelp.text = nil;
        self.footer.text = @"↑ ↓ Categories     → Open category     B Resume";
        return;
    }
    self.optionTitle.text = Text(row->Key);
    self.optionValue.text = Text(row->ValueText());
    if (row->Kind == Menu::RowKind::Info) {
        self.optionHelp.text = Text(row->DynamicText ? row->DynamicText() : row->Text);
    } else {
        self.optionHelp.text = Text(row->Enabled ? row->Help : row->UnavailableReason);
    }
    if (!row->ChoiceImages.empty()) {
        self.optionValue.text = nil;
        if (row->Enabled) self.optionHelp.text = nil;
    }
    self.footer.text = _editingNumber ? @"← → Adjust     A Done     B Back"
        : pane == Menu::Pane::Choices ? @"↑ ↓ Options     A Choose     B Back"
        : @"← Categories     A Select     B Resume";
}
#endif

- (UITableViewCell*)tableView:(UITableView*)table cellForRowAtIndexPath:(NSIndexPath*)index {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
    cell.backgroundColor = Surface();
    cell.selectedBackgroundView = [UIView new];
    cell.selectedBackgroundView.backgroundColor = Selected();
    cell.textLabel.font = Font(16);
    cell.textLabel.textColor = UIColor.whiteColor;
    cell.textLabel.numberOfLines = 0;
    cell.detailTextLabel.font = Font(13);
    cell.detailTextLabel.textColor = Muted();
    cell.detailTextLabel.numberOfLines = 0;
    const auto& document = _model->Doc();
    if (table == self.categories) {
        cell.textLabel.text = Text(document.Tabs[index.row].Title);
#if TARGET_OS_TV
        const bool selected = index.row == NSInteger(_model->TabIndex());
        const bool active = selected && _model->FocusPane() == Menu::Pane::Categories;
        cell.backgroundColor = active ? Selected() : Surface();
        cell.layer.borderWidth = active ? 2 : 0;
        cell.layer.borderColor = Accent().CGColor;
        if (selected) cell.textLabel.textColor = Accent();
#else
        if (_controllerFocus && _model->FocusPane() == Menu::Pane::Categories)
            cell.selectedBackgroundView.backgroundColor = Focused();
#endif
        return cell;
    }
    [self paintControllerFocus:cell at:index];
    if (_model->FocusPane() == Menu::Pane::Choices) {
        const auto& row = *_model->FocusedRow();
        cell.textLabel.text = Text(row.Choices[index.row]);
        const bool enabled = !row.ChoiceAvailable || row.ChoiceAvailable(int(index.row));
        if (!enabled) cell.textLabel.textColor = UIColor.secondaryLabelColor;
        if (row.Value == index.row) cell.accessoryType = UITableViewCellAccessoryCheckmark;
        return cell;
    }

    const auto& row = document.Tabs[_model->TabIndex()].Rows[index.row];
#if TARGET_OS_TV
    cell.textLabel.text = Text(row.Key);
    cell.detailTextLabel.text = row.Kind == Menu::RowKind::Info
        ? Text(row.DynamicText ? row.DynamicText() : row.Text) : Text(row.ValueText());
    cell.detailTextLabel.textColor = Muted();
    if (row.Kind == Menu::RowKind::Heading) cell.textLabel.textColor = Accent();
    if (!row.Enabled) cell.textLabel.textColor = Muted();
    return cell;
#else
    if (row.Kind == Menu::RowKind::Choice && !row.ChoiceImages.empty()) {
        UIStackView* choices = [UIStackView new];
        choices.axis = UILayoutConstraintAxisHorizontal;
        choices.distribution = UIStackViewDistributionFillEqually;
        choices.alignment = UIStackViewAlignmentCenter;
        choices.spacing = 6;
        choices.translatesAutoresizingMaskIntoConstraints = NO;
        [cell.contentView addSubview:choices];
        __weak ReMaskedSettingsPanel* panel = self;
        for (int i = 0; i < int(row.ChoiceImages.size()); ++i) {
            UIButton* icon = [UIButton buttonWithType:UIButtonTypeCustom
                primaryAction:[UIAction actionWithHandler:^(__kindof UIAction*) {
                    [panel writeRow:index.row value:i];
                }]];
            [icon setImage:[UIImage imageNamed:Text(row.ChoiceImages[i])] forState:UIControlStateNormal];
            icon.imageView.contentMode = UIViewContentModeScaleAspectFit;
            icon.clipsToBounds = YES;
            icon.layer.cornerRadius = 8;
            icon.layer.borderWidth = row.Value == i ? 3 : 0;
            icon.layer.borderColor = Accent().CGColor;
            icon.enabled = row.Enabled && (!row.ChoiceAvailable || row.ChoiceAvailable(i));
            icon.accessibilityLabel = Text(row.Choices[i]);
            if (row.Value == i) icon.accessibilityTraits |= UIAccessibilityTraitSelected;
            [icon.heightAnchor constraintEqualToAnchor:icon.widthAnchor].active = YES;
            [choices addArrangedSubview:icon];
        }
        [NSLayoutConstraint activateConstraints:@[
            [choices.leadingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.leadingAnchor],
            [choices.trailingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.trailingAnchor],
            [choices.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:12],
            [choices.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-12]
        ]];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        return cell;
    }
    cell.textLabel.text = Text(row.Key);
    cell.detailTextLabel.text = Text(row.Enabled ? row.Help : row.UnavailableReason);
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    if (!row.Enabled) cell.textLabel.textColor = UIColor.secondaryLabelColor;
    switch (row.Kind) {
    case Menu::RowKind::Heading:
        cell.textLabel.font = Font(16, true);
        cell.textLabel.textColor = Accent();
        break;
    case Menu::RowKind::Info:
        cell.detailTextLabel.text = Text(row.DynamicText ? row.DynamicText() : row.Text);
        break;
    case Menu::RowKind::Toggle: {
#if TARGET_OS_TV
        cell.detailTextLabel.text = Text(row.ValueText() + (row.Help.empty() ? "" : "\n" + row.Help));
#else
        UISwitch* toggle = [UISwitch new];
        toggle.on = row.Value != 0;
        toggle.onTintColor = Accent();
        toggle.enabled = row.Enabled;
        toggle.tag = index.row;
        toggle.accessibilityLabel = Text(row.Key);
        [toggle addTarget:self action:@selector(toggle:) forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = toggle;
#endif
        break;
    }
    case Menu::RowKind::Number: {
        UIStackView* controls = [UIStackView new];
        controls.axis = UILayoutConstraintAxisVertical;
        controls.translatesAutoresizingMaskIntoConstraints = NO;
        UIStackView* labelRow = [UIStackView new];
        labelRow.alignment = UIStackViewAlignmentCenter;
        labelRow.spacing = 8;
        UILabel* label = [UILabel new];
        label.text = Text(row.Key);
        label.textColor = row.Enabled ? UIColor.whiteColor : Muted();
        label.font = Font(16);
        label.numberOfLines = 0;
        [labelRow addArrangedSubview:label];
        UILabel* value = [UILabel new];
        value.text = Text(row.ValueText());
        value.textColor = Accent();
        value.font = Font(13);
        [value setContentCompressionResistancePriority:UILayoutPriorityRequired
                                              forAxis:UILayoutConstraintAxisHorizontal];
        [labelRow addArrangedSubview:value];
        if (row.DefaultValue) {
            const int defaultValue = *row.DefaultValue;
            __weak ReMaskedSettingsPanel* panel = self;
            UIButton* reset = [UIButton buttonWithType:UIButtonTypeSystem
                primaryAction:[UIAction actionWithHandler:^(__kindof UIAction*) {
                    [panel writeRow:index.row value:defaultValue];
                }]];
            [reset setImage:[UIImage systemImageNamed:@"arrow.counterclockwise"]
                   forState:UIControlStateNormal];
            reset.accessibilityLabel = [@"Reset " stringByAppendingString:Text(row.Key)];
            reset.enabled = row.Enabled;
            [reset.widthAnchor constraintEqualToConstant:44].active = YES;
            [reset.heightAnchor constraintEqualToConstant:44].active = YES;
            [labelRow addArrangedSubview:reset];
        }
#if !TARGET_OS_TV
        UISlider* slider = [UISlider new];
        slider.minimumValue = row.Minimum;
        slider.maximumValue = row.Maximum;
        slider.value = row.Value;
        slider.enabled = row.Enabled;
        slider.tag = index.row;
        slider.accessibilityLabel = Text(row.Key);
        [slider addTarget:self action:@selector(slide:) forControlEvents:
            UIControlEventTouchUpInside | UIControlEventTouchUpOutside];
#endif
        [controls addArrangedSubview:labelRow];
#if !TARGET_OS_TV
        [controls addArrangedSubview:slider];
#endif
        const auto& detail = row.Enabled ? row.Help : row.UnavailableReason;
        if (!detail.empty()) {
            UILabel* help = [UILabel new];
            help.text = Text(detail);
            help.textColor = Muted();
            help.font = Font(13);
            help.numberOfLines = 0;
            [controls addArrangedSubview:help];
        }
        cell.textLabel.text = nil;
        cell.detailTextLabel.text = nil;
        [cell.contentView addSubview:controls];
        [NSLayoutConstraint activateConstraints:@[
            [controls.leadingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.leadingAnchor],
            [controls.trailingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.trailingAnchor],
            [controls.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:7],
            [controls.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-7]
        ]];
        break;
    }
    case Menu::RowKind::Choice:
        cell.detailTextLabel.text = Text(row.ValueText() + (row.Help.empty() ? "" : "\n" + row.Help));
        [[fallthrough]];
    case Menu::RowKind::Action:
        if (row.Enabled) {
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        break;
    }
    return cell;
#endif
}

- (void)writeRow:(NSInteger)index value:(int)value {
    _model->SelectRow(index);
    auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index];
    if (!row.Enabled || !row.Write) return;
    const auto result = row.Write(value);
    _model->Refresh();
    [self refreshAppearance];
    if (result.Error) [self showError:Text(result.Message)];
}

- (void)refreshSettings {
    if (!self.isViewLoaded) return;
    _model->Refresh();
    [self refreshAppearance];
}

- (void)refreshAppearance {
    const auto* row = _model->FocusedRow();
    const bool choosing = _model->FocusPane() == Menu::Pane::Choices && row;
    NSString* brand = @"Majora ReMasked";
    NSMutableAttributedString* breadcrumb = [[NSMutableAttributedString alloc]
        initWithString:@"Majora ReMasked / Settings"
        attributes:@{NSForegroundColorAttributeName: UIColor.whiteColor, NSFontAttributeName: Font(19, true)}];
    [breadcrumb addAttribute:NSForegroundColorAttributeName value:Accent()
                       range:NSMakeRange(0, brand.length)];
    self.titleLabel.attributedText = breadcrumb;
    self.categoryTitle.text = choosing ? Text(row->Key) : Text(_model->Doc().Tabs[_model->TabIndex()].Title);
    self.categoryTitle.font = Font(16, true);
    [self.back setTitle:_inGame && !choosing ? @"Resume" : @"Back" forState:UIControlStateNormal];
    self.back.titleLabel.font = Font(15, true);
    [self.categories reloadData];
#if TARGET_OS_TV
    [self refreshTVDetails];
#else
    [self.categories selectRowAtIndexPath:[NSIndexPath indexPathForRow:_model->TabIndex() inSection:0]
                                animated:NO scrollPosition:UITableViewScrollPositionNone];
#endif
    [self.rows reloadData];
#if TARGET_OS_TV
    [self revealTVFocus];
#endif
}

- (void)showError:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Settings" message:message
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

#if !TARGET_OS_TV
- (void)toggle:(UISwitch*)toggle { [self writeRow:toggle.tag value:toggle.on]; }
- (void)slide:(UISlider*)slider {
    const auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[slider.tag];
    const int step = std::max(1, row.Step);
    const int value = row.Minimum + step * std::lround((slider.value - row.Minimum) / step);
    [self writeRow:slider.tag value:std::clamp(value, row.Minimum, row.Maximum)];
}
#endif

- (void)tableView:(UITableView*)table didSelectRowAtIndexPath:(NSIndexPath*)index {
    _editingNumber = false;
    if (table == self.categories) {
        _model->SelectTab(index.row);
        [self refreshAppearance];
        [self.rows setContentOffset:CGPointZero animated:NO];
        return;
    }
    [table deselectRowAtIndexPath:index animated:YES];
    if (_model->FocusPane() == Menu::Pane::Choices) {
        _model->SelectChoice(index.row);
        [self refreshAppearance];
        [self updateRowFocus:YES];
        if (_model->StatusIsError()) {
            [self showError:Text(_model->Status())];
            _model->SetStatus({}, false);
        }
        return;
    }
    _model->SelectRow(index.row);
    const auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index.row];
    if (!row.Enabled) return;
    if (row.Activate) {
        const auto result = row.Activate();
        _model->Refresh();
        [self refreshAppearance];
        if (result.Error) [self showError:Text(result.Message)];
        return;
    }
    if (row.Kind != Menu::RowKind::Choice || !row.ChoiceImages.empty()) return;
    _model->OpenChoices();
    [self refreshAppearance];
    [self updateRowFocus:YES];
}
@end

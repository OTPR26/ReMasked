// SPDX-License-Identifier: GPL-2.0-or-later
#import "SettingsPanel.h"
#import "EuropeanSetup.h"
#include <TargetConditionals.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Menu = Oot3dNativeGame::Menu;

// ReFramed Purple palette mapped 1:1 to Ocarina ReTuned 1.2.0 surface roles.
static UIColor* RootBg()         { return [UIColor colorWithRed:8/255.0   green:7/255.0   blue:13/255.0  alpha:1]; }
static UIColor* TabBarBg()       { return [UIColor colorWithRed:21/255.0  green:16/255.0  blue:33/255.0  alpha:1]; }
static UIColor* LeftPaneBg()     { if ([NSUserDefaults.standardUserDefaults boolForKey:@"ReMasked.Azahar.HighContrast"]) return UIColor.blackColor; return [UIColor colorWithRed:12/255.0  green:9/255.0   blue:20/255.0  alpha:1]; }
static UIColor* RightPaneBg()    { if ([NSUserDefaults.standardUserDefaults boolForKey:@"ReMasked.Azahar.HighContrast"]) return UIColor.blackColor; return [UIColor colorWithRed:17/255.0  green:13/255.0  blue:27/255.0  alpha:1]; }
static UIColor* BarIdle()        { return [UIColor colorWithRed:21/255.0  green:16/255.0  blue:34/255.0  alpha:1]; }
static UIColor* BarSelected()    { return [UIColor colorWithRed:49/255.0  green:27/255.0  blue:80/255.0  alpha:1]; }
static UIColor* BarFocused()     { return [UIColor colorWithRed:66/255.0  green:34/255.0  blue:107/255.0 alpha:1]; }
static UIColor* ControlWell()    { return [UIColor colorWithRed:27/255.0  green:20/255.0  blue:43/255.0  alpha:1]; }
static UIColor* Accent()         { return [UIColor colorWithRed:185/255.0 green:125/255.0 blue:242/255.0 alpha:1]; }
static UIColor* AccentTitle()    { return [UIColor colorWithRed:201/255.0 green:152/255.0 blue:255/255.0 alpha:1]; }
static UIColor* AccentBright()   { return [UIColor colorWithRed:218/255.0 green:184/255.0 blue:255/255.0 alpha:1]; }
static UIColor* OuterBorder()    { return [UIColor colorWithRed:148/255.0 green:108/255.0 blue:196/255.0 alpha:.50]; }
static UIColor* DividerCol()     { return [UIColor colorWithRed:148/255.0 green:108/255.0 blue:196/255.0 alpha:.48]; }
static UIColor* IdleBorder()     { if ([NSUserDefaults.standardUserDefaults boolForKey:@"ReMasked.Azahar.HighContrast"]) return UIColor.lightGrayColor; return [UIColor colorWithRed:148/255.0 green:108/255.0 blue:196/255.0 alpha:.29]; }
static UIColor* SectionText()    { if ([NSUserDefaults.standardUserDefaults boolForKey:@"ReMasked.Azahar.HighContrast"]) return UIColor.whiteColor; return [UIColor colorWithRed:180/255.0 green:146/255.0 blue:220/255.0 alpha:.84]; }
static UIColor* TextPrimary()    { if ([NSUserDefaults.standardUserDefaults boolForKey:@"ReMasked.Azahar.HighContrast"]) return UIColor.whiteColor; return [UIColor colorWithRed:242/255.0 green:239/255.0 blue:248/255.0 alpha:1]; }
static UIColor* TextSoft()       { return [UIColor colorWithRed:230/255.0 green:223/255.0 blue:240/255.0 alpha:1]; }
static UIColor* Muted()          { if ([NSUserDefaults.standardUserDefaults boolForKey:@"ReMasked.Azahar.HighContrast"]) return UIColor.whiteColor; return [UIColor colorWithRed:176/255.0 green:164/255.0 blue:196/255.0 alpha:1]; }
static UIColor* PillWell()       { return [UIColor colorWithRed:10/255.0  green:7/255.0   blue:18/255.0  alpha:1]; }
static UIColor* PillOn()         { return [UIColor colorWithRed:143/255.0 green:78/255.0  blue:230/255.0 alpha:1]; }
static UIColor* PillOff()        { return [UIColor colorWithRed:59/255.0  green:48/255.0  blue:79/255.0  alpha:1]; }

static NSString* Text(const std::string& text) {
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

static CGFloat MenuScale() {
    NSNumber* value = [NSUserDefaults.standardUserDefaults objectForKey:@"ReMasked.Azahar.MenuScale"];
    return value ? std::clamp(value.doubleValue / 100.0, .50, 1.25) : 1.0;
}

static UIFont* Font(CGFloat size, bool bold = false) {
    size *= MenuScale() * (TARGET_OS_TV ? 1.72 : 1.0);
    return [UIFont fontWithName:bold ? @"FiraSans-Bold" : @"FiraSans-Regular" size:size]
        ?: [UIFont systemFontOfSize:size weight:bold ? UIFontWeightBold : UIFontWeightRegular];
}

static std::string FallbackHelp(const Menu::Row& row) {
    if (!row.Enabled && !row.UnavailableReason.empty()) return row.UnavailableReason;
    if (!row.Help.empty()) return row.Help;
    const std::string& k = row.Key;
    if (k == "Menu size") return "Scales the settings interface relative to display height without changing gameplay HUD.";
    if (k == "Reset menu size") return "Restore the default 1.00× settings interface size.";
    if (k == "Volume") return "Adjust the master volume of all game audio.";
    if (k == "Mute") return "Silence all game audio. Turn off to restore the previous volume.";
    if (k == "Mute music") return "Silence background and battle music while keeping sound effects and songs audible.";
    if (k == "Mute when unfocused") return "Mute audio automatically when the app moves into the background.";
    if (k == "Horizontal sensitivity") return "Adjust horizontal gyro aiming speed (default 100%).";
    if (k == "Vertical sensitivity") return "Adjust vertical gyro aiming speed independently from horizontal sensitivity.";
    if (k == "Invert aim X") return "Reverse horizontal motion aiming direction.";
    if (k == "Invert aim Y") return "Reverse vertical motion aiming direction.";
    if (k == "Aim source") return "Choose whether first-person aiming uses motion plus right stick or right stick only.";
    if (k == "Motion device") return "Choose whether motion aiming prefers a connected controller or built-in device sensors.";
    if (k == "Movement stick dead zone") return "Ignore small resting drift near the center of the movement analog stick.";
    if (k == "Camera stick dead zone") return "Ignore small resting drift near the center of the camera analog stick.";
    if (k == "Trigger dead zone") return "Set how far analog triggers must be pressed before registering input.";
    if (k == "Hide item menu button prompts") return "Hide equip-button prompts in the Items menu.";
    if (k == "Single-screen game instructions") return "Show single-screen menu hints tailored for controller play.";
    if (k == "Controller neutral item prompts") return "Display controller-neutral item button prompts.";
    if (k == "Internal resolution") return "Set the 3D rendering resolution scale. Higher scales look sharper and use more GPU time.";
    if (k == "Texture filter") return "Choose how game textures are filtered when upscaled.";
    if (k == "Remember compiled shaders") return "Cache compiled shaders between launches to reduce in-game stutter.";
    if (k == "Camera Distance (x)") return "Adjust how far the third-person camera sits behind Link.";
    if (k == "Overall HUD scale") return "Resize the gameplay HUD elements together.";
    if (k == "Overall HUD opacity") return "Set the transparency of the gameplay HUD.";
    if (k == "Heart spacing") return "Adjust spacing between hearts on the HUD.";
    if (k == "Magic meter height") return "Adjust the vertical scale of the magic meter.";
    if (k == "Walk speed (x)" || k == "Climb speed (x)" || k == "Swim speed (x)")
        return "Adjust Link's movement speed multiplier. 1.00× is the original game speed.";
    if (k == "Disable low-heart beeping") return "Silence the low-health warning chime.";
    if (k == "Disable Tatl reminders") return "Prevent Tatl from nagging during exploration.";
    if (k == "Damage taken") return "Multiply incoming damage taken by Link.";
    if (k == "Show touch controls") return "Show or hide the virtual controller overlay during gameplay.";
    if (k == "Touch-control opacity") return "Adjust how opaque the virtual touch buttons appear over gameplay.";
    if (k == "Touch-control size") return "Resize the virtual touch controls.";
    if (k == "Touch vibration") return "Play light haptic feedback when pressing virtual controls.";
    if (k == "Hide with a controller") return "Automatically hide touch controls while a hardware controller is connected.";
    if (k == "Movement stick position") return "Keep the virtual stick fixed in place or spawn it where your thumb touches.";
    if (k == "Camera touch mode") return "Choose between a virtual right stick or dragging anywhere on the right side to look.";
    if (k == "Shoulder labels") return "Show shoulder button labels on virtual L/R/ZL/ZR controls.";
    if (row.Kind == Menu::RowKind::Choice) return "Press → or A to select from the available options.";
    if (row.Kind == Menu::RowKind::Number) return "Press → or A to adjust this value using ← and →.";
    if (row.Kind == Menu::RowKind::Toggle) return "Press A, or ← / →, to toggle this setting on or off.";
    if (row.Kind == Menu::RowKind::Action) return "Press A to perform this action.";
    return "";
}

// ReTuned TopTabButton: transparent top edge fade + crisp active bottom bar.
@interface ReMaskedSettingsTab : UIButton
@end
@implementation ReMaskedSettingsTab
#if TARGET_OS_TV
// Shoulder navigation owns selection. UIKit focus can lag behind a tab change.
- (BOOL)canBecomeFocused { return NO; }
#endif
- (void)setSelected:(BOOL)value { [super setSelected:value]; [self setNeedsDisplay]; }
- (void)setHighlighted:(BOOL)value { [super setHighlighted:value]; [self setNeedsDisplay]; }
- (void)drawRect:(CGRect)rect {
    [super drawRect:rect];
#if TARGET_OS_TV
    if (!self.selected) return;
#else
    if (!self.selected && !self.highlighted && !self.focused) return;
#endif
    CGContextRef context = UIGraphicsGetCurrentContext();
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGFloat r, g, b;
    [Accent() getRed:&r green:&g blue:&b alpha:nullptr];
    CGFloat colors[] = {r, g, b, 0.0, r, g, b, (self.selected ? 64.0 : 36.0) / 255.0};
    CGGradientRef gradient = CGGradientCreateWithColorComponents(space, colors, nullptr, 2);
    const CGFloat h = CGRectGetHeight(self.bounds), w = CGRectGetWidth(self.bounds);
    CGContextDrawLinearGradient(context, gradient, CGPointZero, CGPointMake(0, h), 0);
    CGGradientRelease(gradient);
    CGColorSpaceRelease(space);
    if (self.selected || self.focused) {
        const CGFloat inset = self.selected ? 8.0 : 12.0;
        const CGFloat thickness = self.selected ? (TARGET_OS_TV ? 4.5 : 3.5) : 2.5;
        [[Accent() colorWithAlphaComponent:self.selected ? 1.0 : 170.0 / 255.0] setFill];
        [[UIBezierPath bezierPathWithRoundedRect:CGRectMake(inset, h - thickness, w - 2 * inset, thickness)
                                    cornerRadius:2.0] fill];
    }
}
@end

// ReTuned inline OFF | ON segmented pill control.
@interface ReMaskedTogglePill : UIView
@property(nonatomic, assign) BOOL on;
@property(nonatomic, assign) BOOL enabled;
@end
@implementation ReMaskedTogglePill
- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.opaque = NO;
        self.backgroundColor = UIColor.clearColor;
        self.userInteractionEnabled = NO;
        _enabled = YES;
    }
    return self;
}
- (void)setOn:(BOOL)on { _on = on; [self setNeedsDisplay]; }
- (void)setEnabled:(BOOL)enabled { _enabled = enabled; [self setNeedsDisplay]; }
- (void)drawRect:(CGRect)rect {
    const CGFloat w = CGRectGetWidth(rect), h = CGRectGetHeight(rect);
    if (w < 8 || h < 8) return;
    UIBezierPath* well = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(rect, 0.5, 0.5) cornerRadius:7.0];
    [PillWell() setFill];
    [well fill];
    [[OuterBorder() colorWithAlphaComponent:0.45] setStroke];
    well.lineWidth = 1.0;
    [well stroke];

    const CGFloat half = w * 0.5;
    const CGFloat pad = 2.5;
    const CGRect segRect = _on
        ? CGRectMake(half + 1.0, pad, half - pad - 1.0, h - 2 * pad)
        : CGRectMake(pad, pad, half - pad - 1.0, h - 2 * pad);
    UIBezierPath* seg = [UIBezierPath bezierPathWithRoundedRect:segRect cornerRadius:5.0];
    UIColor* fillCol = !_enabled ? [PillOff() colorWithAlphaComponent:0.45] : (_on ? PillOn() : PillOff());
    [fillCol setFill];
    [seg fill];

    UIFont* f = Font(11.0, true);
    UIColor* activeFg = _enabled ? TextPrimary() : Muted();
    UIColor* dimFg = [Muted() colorWithAlphaComponent:0.55];
    NSDictionary* offAttr = @{NSFontAttributeName: f, NSForegroundColorAttributeName: _on ? dimFg : activeFg};
    NSDictionary* onAttr  = @{NSFontAttributeName: f, NSForegroundColorAttributeName: _on ? activeFg : dimFg};
    CGSize offSz = [@"OFF" sizeWithAttributes:offAttr];
    CGSize onSz  = [@"ON" sizeWithAttributes:onAttr];
    [@"OFF" drawAtPoint:CGPointMake((half - offSz.width) * 0.5, (h - offSz.height) * 0.5) withAttributes:offAttr];
    [@"ON"  drawAtPoint:CGPointMake(half + (half - onSz.width) * 0.5, (h - onSz.height) * 0.5) withAttributes:onAttr];
}
@end

// ReTuned thick rounded pill slider bar (supports both tvOS controller & iOS touch drag).
@interface ReMaskedSliderBar : UIControl
@property(nonatomic, assign) double minimumValue;
@property(nonatomic, assign) double maximumValue;
@property(nonatomic, assign) double value;
@property(nonatomic, assign) double step;
@property(nonatomic, assign) BOOL editing;
@property(nonatomic, copy) void (^onValueChanged)(int value);
@end
@implementation ReMaskedSliderBar
- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.opaque = NO;
        self.backgroundColor = UIColor.clearColor;
        _step = 1.0;
    }
    return self;
}
- (void)setValue:(double)value { _value = value; [self setNeedsDisplay]; }
- (void)setEditing:(BOOL)editing { _editing = editing; [self setNeedsDisplay]; }
- (void)drawRect:(CGRect)rect {
    const CGFloat w = CGRectGetWidth(rect), h = CGRectGetHeight(rect);
    if (w < 20 || h < 10) return;
    const CGFloat radius = std::min(10.0, h * 0.36);
    const CGRect trackRect = CGRectInset(rect, 1.0, 1.0);
    UIBezierPath* track = [UIBezierPath bezierPathWithRoundedRect:trackRect cornerRadius:radius];
    [ControlWell() setFill];
    [track fill];

    const double span = std::max(1e-6, _maximumValue - _minimumValue);
    const CGFloat frac = std::clamp((_value - _minimumValue) / span, 0.0, 1.0);
    const CGFloat thumbW = TARGET_OS_TV ? 28.0 : 20.0;
    const CGFloat usable = std::max(0.0, CGRectGetWidth(trackRect) - thumbW);
    const CGFloat thumbX = CGRectGetMinX(trackRect) + frac * usable;

    // Progress wash up to thumb center
    const CGRect fillRect = CGRectMake(CGRectGetMinX(trackRect), CGRectGetMinY(trackRect),
                                       std::min(CGRectGetWidth(trackRect), (thumbX - CGRectGetMinX(trackRect)) + thumbW * 0.5),
                                       CGRectGetHeight(trackRect));
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    CGContextSaveGState(ctx);
    [track addClip];
    [[Accent() colorWithAlphaComponent:_editing ? 0.44 : 0.28] setFill];
    CGContextFillRect(ctx, fillRect);
    CGContextRestoreGState(ctx);

    [(_editing ? AccentBright() : IdleBorder()) setStroke];
    track.lineWidth = _editing ? 2.0 : 1.0;
    [track stroke];

    const CGRect thumbRect = CGRectMake(thumbX, CGRectGetMinY(trackRect) + 1.5, thumbW, CGRectGetHeight(trackRect) - 3.0);
    UIBezierPath* thumb = [UIBezierPath bezierPathWithRoundedRect:thumbRect cornerRadius:std::min(8.5, thumbW * 0.42)];
    [(self.enabled ? (_editing ? AccentBright() : Accent()) : Muted()) setFill];
    [thumb fill];
}
#if !TARGET_OS_TV
- (void)applyTouchPoint:(CGPoint)pt {
    if (!self.enabled) return;
    const CGFloat w = std::max(1.0, CGRectGetWidth(self.bounds) - 20.0);
    const double frac = std::clamp((pt.x - 10.0) / w, 0.0, 1.0);
    const double raw = _minimumValue + frac * (_maximumValue - _minimumValue);
    const double st = std::max(1.0, _step);
    const int stepped = int(std::lround(_minimumValue + st * std::lround((raw - _minimumValue) / st)));
    const int clamped = std::clamp(stepped, int(std::lround(_minimumValue)), int(std::lround(_maximumValue)));
    if (clamped != int(std::lround(_value))) {
        _value = clamped;
        [self setNeedsDisplay];
        if (self.onValueChanged) self.onValueChanged(clamped);
    }
}
- (BOOL)beginTrackingWithTouch:(UITouch*)touch withEvent:(UIEvent*)event {
    [self applyTouchPoint:[touch locationInView:self]];
    return YES;
}
- (BOOL)continueTrackingWithTouch:(UITouch*)touch withEvent:(UIEvent*)event {
    [self applyTouchPoint:[touch locationInView:self]];
    return YES;
}
#endif
@end

// ReTuned left-pane option bar cell (supports SectionHeading, OptionBar, and OptionToggleBar).
@interface ReMaskedOptionCell : UITableViewCell
@property(nonatomic, strong) UIView* cardView;
@property(nonatomic, strong) UIView* stripeView;
@property(nonatomic, strong) UILabel* headingLabel;
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* valueLabel;
@property(nonatomic, strong) ReMaskedTogglePill* pillView;
@property(nonatomic, assign) BOOL isHeadingRow;
@property(nonatomic, assign) BOOL isToggleRow;
@property(nonatomic, assign) BOOL showStripe;
@end

@implementation ReMaskedOptionCell
- (instancetype)initWithStyle:(UITableViewCellStyle)style reuseIdentifier:(NSString*)reuseIdentifier {
    if ((self = [super initWithStyle:style reuseIdentifier:reuseIdentifier])) {
        self.backgroundColor = UIColor.clearColor;
        self.contentView.backgroundColor = UIColor.clearColor;
        self.selectionStyle = UITableViewCellSelectionStyleNone;

        self.headingLabel = [UILabel new];
        self.headingLabel.textColor = SectionText();
        [self.contentView addSubview:self.headingLabel];

        self.cardView = [UIView new];
        self.cardView.layer.cornerRadius = 12.0;
        self.cardView.clipsToBounds = YES;
        [self.contentView addSubview:self.cardView];

        self.stripeView = [UIView new];
        self.stripeView.backgroundColor = AccentTitle();
        self.stripeView.layer.cornerRadius = 2.0;
        [self.cardView addSubview:self.stripeView];

        self.titleLabel = [UILabel new];
        self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        [self.cardView addSubview:self.titleLabel];

        self.valueLabel = [UILabel new];
        self.valueLabel.textAlignment = NSTextAlignmentRight;
        self.valueLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        [self.cardView addSubview:self.valueLabel];

        self.pillView = [ReMaskedTogglePill new];
        [self.cardView addSubview:self.pillView];
    }
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    const CGRect b = self.contentView.bounds;
    const CGFloat insetX = TARGET_OS_TV ? 26.0 : 14.0;
    const CGFloat gapY = TARGET_OS_TV ? 6.0 : 4.5;
    if (self.isHeadingRow) {
        self.cardView.hidden = YES;
        self.headingLabel.hidden = NO;
        self.headingLabel.frame = CGRectMake(insetX + 4.0, CGRectGetHeight(b) - (TARGET_OS_TV ? 38.0 : 24.0),
                                             std::max(0.0, CGRectGetWidth(b) - 2 * insetX - 8.0),
                                             TARGET_OS_TV ? 32.0 : 20.0);
        return;
    }
    self.headingLabel.hidden = YES;
    self.cardView.hidden = NO;
    const CGRect cardRect = CGRectMake(insetX, gapY, std::max(0.0, CGRectGetWidth(b) - 2 * insetX),
                                       std::max(0.0, CGRectGetHeight(b) - 2 * gapY));
    self.cardView.frame = cardRect;
    const CGFloat cw = CGRectGetWidth(cardRect), ch = CGRectGetHeight(cardRect);

    self.stripeView.hidden = !self.showStripe;
    self.stripeView.frame = CGRectMake(5.0, 9.0, TARGET_OS_TV ? 4.5 : 3.5, std::max(0.0, ch - 18.0));

    const CGFloat padLeft = (TARGET_OS_TV ? 20.0 : 14.0) + (self.showStripe ? 6.0 : 0.0);
    const CGFloat padRight = TARGET_OS_TV ? 20.0 : 14.0;

    if (self.isToggleRow) {
        self.valueLabel.hidden = YES;
        self.pillView.hidden = NO;
        const CGFloat pillW = TARGET_OS_TV ? 132.0 * MenuScale() : 82.0 * MenuScale();
        const CGFloat pillH = TARGET_OS_TV ? 42.0 * MenuScale() : 27.0 * MenuScale();
        self.pillView.frame = CGRectMake(cw - padRight - pillW, (ch - pillH) * 0.5, pillW, pillH);
        const CGFloat titleW = std::max(0.0, CGRectGetMinX(self.pillView.frame) - padLeft - 10.0);
        self.titleLabel.frame = CGRectMake(padLeft, 0, titleW, ch);
    } else {
        self.pillView.hidden = YES;
        const BOOL hasVal = self.valueLabel.text.length > 0;
        self.valueLabel.hidden = !hasVal;
        CGFloat valW = 0;
        if (hasVal) {
            CGSize measured = [self.valueLabel sizeThatFits:CGSizeMake(cw * 0.42, ch)];
            valW = std::min(measured.width + 4.0, cw * 0.42);
            self.valueLabel.frame = CGRectMake(cw - padRight - valW, 0, valW, ch);
        }
        const CGFloat titleW = std::max(0.0, cw - padLeft - padRight - (valW > 0 ? valW + 10.0 : 0));
        self.titleLabel.frame = CGRectMake(padLeft, 0, titleW, ch);
    }
}
@end

@interface ReMaskedSettingsPanel () <UITableViewDataSource, UITableViewDelegate> {
    std::unique_ptr<Menu::Model> _model;
    std::function<std::optional<Menu::Input>()> _input;
    std::function<bool()> _controllerClose;
    bool _controllerCloseHeld;
    void (^_close)(void);
    double _lastInputTime;
    bool _controllerFocus;
    bool _inGame;
    UIControl* _dropdownBackdrop;
    UIScrollView* _choicePopup;
    bool _groupActive;
    int _groupRow, _dropdown, _reportStart;
    int _heldDirection;
    double _nextMove;
    std::vector<Menu::Row> _entries;
    bool _rightHeld, _leftHeld, _confirmHeld, _backHeld, _editingNumber;
    bool _suppressConfirm, _suppressBack;
    std::vector<std::size_t> _savedTabRows;
}
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* headerHintLabel;
@property(nonatomic, strong) UIButton* back;
@property(nonatomic, strong) UIView* containerView;
@property(nonatomic, strong) UIScrollView* tabStrip;
@property(nonatomic, strong) UIStackView* tabs;
@property(nonatomic, strong) UIView* tabDivider;
@property(nonatomic, strong) UITableView* categories;
@property(nonatomic, strong) UIView* paneDivider;
@property(nonatomic, strong) UIView* rightPane;
@property(nonatomic, strong) UILabel* detailTitle;
@property(nonatomic, strong) UILabel* detailHelp;
@property(nonatomic, strong) UIView* detailDivider;
@property(nonatomic, strong) UIScrollView* detailScroll;
@property(nonatomic, strong) UIStackView* detailStack;
@property(nonatomic, strong) ReMaskedSliderBar* activeSlider;
@property(nonatomic, strong) UILabel* activeSliderValue;
@property(nonatomic, strong) CADisplayLink* inputDisplayLink;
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
        _savedTabRows.assign(document.Tabs.size(), 0);
        for (std::size_t t = 0; t < document.Tabs.size(); ++t) {
            for (std::size_t r = 0; r < document.Tabs[t].Rows.size(); ++r) {
                if (document.Tabs[t].Rows[r].Focusable()) {
                    _savedTabRows[t] = r;
                    break;
                }
            }
        }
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

#if TARGET_OS_TV
// Swallow Siri Remote Menu presses so Back returns to the left pane or resumes gameplay
// instead of exiting to the Apple TV Home Screen (matching Wind Waker HD tvOS).
- (void)pressesBegan:(NSSet<UIPress*>*)presses withEvent:(UIPressesEvent*)event {
    for (UIPress* press in presses) {
        if (press.type == UIPressTypeMenu) {
            [self handleBackAction];
            return;
        }
    }
    [super pressesBegan:presses withEvent:event];
}
- (void)pressesEnded:(NSSet<UIPress*>*)presses withEvent:(UIPressesEvent*)event {
    for (UIPress* press in presses) {
        if (press.type == UIPressTypeMenu) return;
    }
    [super pressesEnded:presses withEvent:event];
}
#endif

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = RootBg();
    self.view.tintColor = Accent();
    self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;

    // Header row above outer container: clean white "Settings" left, hint/button right.
    self.titleLabel = [UILabel new];
    self.titleLabel.text = @"Settings";
    self.titleLabel.textColor = TextPrimary();
    [self.view addSubview:self.titleLabel];

    self.headerHintLabel = [UILabel new];
    self.headerHintLabel.textColor = Muted();
    self.headerHintLabel.textAlignment = NSTextAlignmentRight;
    self.headerHintLabel.adjustsFontSizeToFitWidth = YES;
    self.headerHintLabel.minimumScaleFactor = 0.7;
    [self.view addSubview:self.headerHintLabel];

    self.back = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.back setTitleColor:TextPrimary() forState:UIControlStateNormal];
    self.back.backgroundColor = ControlWell();
    self.back.layer.cornerRadius = 10.0;
    self.back.layer.borderWidth = 1.0;
    self.back.layer.borderColor = IdleBorder().CGColor;
    [self.back addTarget:self action:@selector(handleBackAction) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:self.back];
#if TARGET_OS_TV
    self.back.hidden = YES;
    _controllerFocus = true;
#endif

    // Unified rounded bordered outer container (matching Ocarina ReTuned ##SettingsContainer).
    self.containerView = [UIView new];
    self.containerView.backgroundColor = LeftPaneBg();
    self.containerView.layer.cornerRadius = 14.0;
    self.containerView.layer.borderWidth = 1.0;
    self.containerView.layer.borderColor = OuterBorder().CGColor;
    self.containerView.clipsToBounds = YES;
    [self.view addSubview:self.containerView];

    // Flat top tab strip inside container.
    self.tabStrip = [UIScrollView new];
    self.tabStrip.showsHorizontalScrollIndicator = NO;
    self.tabStrip.backgroundColor = TabBarBg();
    self.tabs = [UIStackView new];
    self.tabs.distribution = UIStackViewDistributionFillEqually;
    for (const auto& tab : _model->Doc().Tabs) {
        ReMaskedSettingsTab* button = [ReMaskedSettingsTab buttonWithType:UIButtonTypeCustom];
        [button setTitleColor:Muted() forState:UIControlStateNormal];
        [button setTitleColor:TextPrimary() forState:UIControlStateSelected];
        button.tag = self.tabs.arrangedSubviews.count;
        [button setTitle:Text(tab.Title) forState:UIControlStateNormal];
        [button addTarget:self action:@selector(changeTab:) forControlEvents:UIControlEventTouchUpInside];
        [self.tabs addArrangedSubview:button];
    }
    [self.tabStrip addSubview:self.tabs];
    [self.containerView addSubview:self.tabStrip];

    self.tabDivider = [UIView new];
    self.tabDivider.backgroundColor = DividerCol();
    [self.containerView addSubview:self.tabDivider];

    // Left pane: scrollable list of ReTuned SectionHeading / OptionBar / OptionToggleBar cells.
    self.categories = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
    self.categories.dataSource = self;
    self.categories.delegate = self;
    self.categories.backgroundColor = LeftPaneBg();
#if !TARGET_OS_TV
    self.categories.separatorStyle = UITableViewCellSeparatorStyleNone;
#endif
    self.categories.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    self.categories.contentInset = UIEdgeInsetsMake(TARGET_OS_TV ? 18 : 10, 0, TARGET_OS_TV ? 26 : 16, 0);
    self.categories.estimatedRowHeight = 0;
#if TARGET_OS_TV
    self.categories.allowsSelection = NO;
#endif
    [self.categories registerClass:[ReMaskedOptionCell class] forCellReuseIdentifier:@"Opt"];
    [self.containerView addSubview:self.categories];

    self.paneDivider = [UIView new];
    self.paneDivider.backgroundColor = DividerCol();
    [self.containerView addSubview:self.paneDivider];

    // Right pane: DetailHeader + live interactive detail stack.
    self.rightPane = [UIView new];
    self.rightPane.backgroundColor = RightPaneBg();
    [self.containerView addSubview:self.rightPane];

    self.detailTitle = [UILabel new];
    self.detailTitle.textColor = AccentTitle();
    self.detailTitle.numberOfLines = 2;
    self.detailTitle.adjustsFontSizeToFitWidth = YES;
    self.detailTitle.minimumScaleFactor = 0.75;
    [self.rightPane addSubview:self.detailTitle];

    self.detailHelp = [UILabel new];
    self.detailHelp.textColor = Muted();
    self.detailHelp.numberOfLines = 0;
    [self.rightPane addSubview:self.detailHelp];

    self.detailDivider = [UIView new];
    self.detailDivider.backgroundColor = DividerCol();
    [self.rightPane addSubview:self.detailDivider];

    self.detailScroll = [UIScrollView new];
    self.detailScroll.showsVerticalScrollIndicator = YES;
    self.detailScroll.alwaysBounceVertical = NO;
    [self.rightPane addSubview:self.detailScroll];

    self.detailStack = [UIStackView new];
    self.detailStack.axis = UILayoutConstraintAxisVertical;
    self.detailStack.spacing = TARGET_OS_TV ? 12.0 : 9.0;
    self.detailStack.translatesAutoresizingMaskIntoConstraints = NO;
    [self.detailScroll addSubview:self.detailStack];
    [NSLayoutConstraint activateConstraints:@[
        [self.detailStack.leadingAnchor constraintEqualToAnchor:self.detailScroll.contentLayoutGuide.leadingAnchor],
        [self.detailStack.trailingAnchor constraintEqualToAnchor:self.detailScroll.contentLayoutGuide.trailingAnchor],
        [self.detailStack.topAnchor constraintEqualToAnchor:self.detailScroll.contentLayoutGuide.topAnchor],
        [self.detailStack.bottomAnchor constraintEqualToAnchor:self.detailScroll.contentLayoutGuide.bottomAnchor],
        [self.detailStack.widthAnchor constraintEqualToAnchor:self.detailScroll.frameLayoutGuide.widthAnchor]
    ]];

    _model->Open();
    _model->SelectTab(0);
    [self refreshAppearance];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    const CGRect safe = UIEdgeInsetsInsetRect(self.view.bounds, self.view.safeAreaInsets);
    const CGFloat x = CGRectGetMinX(safe), y = CGRectGetMinY(safe);
    const CGFloat w = CGRectGetWidth(safe), h = CGRectGetHeight(safe);
    const BOOL landscape = w > h;

    const CGFloat padX = TARGET_OS_TV ? 36.0 : (landscape ? 22.0 : 10.0);
    const CGFloat padY = TARGET_OS_TV ? 22.0 : (landscape ? 12.0 : 8.0);
    const CGFloat headerH = TARGET_OS_TV ? 54.0 : 38.0;
    const CGFloat headerGap = TARGET_OS_TV ? 14.0 : 8.0;

    const CGFloat contentX = x + padX;
    const CGFloat contentW = std::max(0.0, w - 2 * padX);
    const CGFloat headerY = y + padY;

#if TARGET_OS_TV
    self.titleLabel.frame = CGRectMake(contentX + 2, headerY, 280.0, headerH);
    self.headerHintLabel.hidden = NO;
    self.headerHintLabel.frame = CGRectMake(contentX + 290.0, headerY,
                                            std::max(0.0, contentW - 294.0), headerH);
#else
    const CGFloat backW = 86.0;
    self.back.frame = CGRectMake(contentX + contentW - backW, headerY + 2, backW, headerH - 4);
    self.titleLabel.frame = CGRectMake(contentX + 2, headerY, 150.0, headerH);
    const BOOL showHint = landscape && contentW > 640.0;
    self.headerHintLabel.hidden = !showHint;
    if (showHint) {
        self.headerHintLabel.frame = CGRectMake(contentX + 160.0, headerY,
                                                std::max(0.0, contentW - 160.0 - backW - 16.0), headerH);
    }
#endif

    const CGFloat containerY = headerY + headerH + headerGap;
    const CGFloat containerH = std::max(0.0, h - 2 * padY - headerH - headerGap);
    self.containerView.frame = CGRectMake(contentX, containerY, contentW, containerH);

    // Top tab strip inside container
    const CGFloat tabH = TARGET_OS_TV ? std::max(64.0, 56.0 * MenuScale()) : std::max(46.0, 42.0 * MenuScale());
    self.tabStrip.frame = CGRectMake(0, 0, contentW, tabH);
    const CGFloat minSlot = ([@"Gameplay" sizeWithAttributes:@{NSFontAttributeName: Font(14.5, true)}].width) + (TARGET_OS_TV ? 36.0 : 20.0);
    const CGFloat totalTabsW = std::max(contentW, minSlot * self.tabs.arrangedSubviews.count);
    self.tabs.frame = CGRectMake(0, 0, totalTabsW, tabH);
    self.tabStrip.contentSize = self.tabs.bounds.size;
    if (_model->TabIndex() < self.tabs.arrangedSubviews.count) {
        [self.tabStrip scrollRectToVisible:self.tabs.arrangedSubviews[_model->TabIndex()].frame animated:NO];
    }

    const CGFloat divH = 1.5;
    self.tabDivider.frame = CGRectMake(0, tabH, contentW, divH);

    // Two-pane body (42% / 58% matching Ocarina ReTuned)
    const CGFloat bodyY = tabH + divH;
    const CGFloat bodyH = std::max(0.0, containerH - bodyY);
    const CGFloat leftW = TARGET_OS_TV
        ? std::clamp(contentW * 0.42, 420.0, 740.0)
        : (landscape ? std::clamp(contentW * 0.42, 220.0, 440.0) : std::clamp(contentW * 0.44, 145.0, 220.0));
    self.categories.frame = CGRectMake(0, bodyY, leftW, bodyH);
    self.paneDivider.frame = CGRectMake(leftW, bodyY, 1.0, bodyH);

    const CGFloat rightX = leftW + 1.0;
    const CGFloat rightW = std::max(0.0, contentW - rightX);
    self.rightPane.frame = CGRectMake(rightX, bodyY, rightW, bodyH);

    // Right DetailHeader layout
    const CGFloat rPadX = TARGET_OS_TV ? 38.0 : (landscape ? 24.0 : 14.0);
    const CGFloat rPadY = TARGET_OS_TV ? 28.0 : 16.0;
    const CGFloat innerW = std::max(0.0, rightW - 2 * rPadX);

    CGSize titleSz = [self.detailTitle sizeThatFits:CGSizeMake(innerW, 120.0)];
    self.detailTitle.frame = CGRectMake(rPadX, rPadY, innerW, std::max(TARGET_OS_TV ? 42.0 : 26.0, titleSz.height));

    CGFloat curY = CGRectGetMaxY(self.detailTitle.frame) + (TARGET_OS_TV ? 10.0 : 6.0);
    if (self.detailHelp.text.length > 0) {
        self.detailHelp.hidden = NO;
        CGSize helpSz = [self.detailHelp sizeThatFits:CGSizeMake(innerW, 180.0)];
        self.detailHelp.frame = CGRectMake(rPadX, curY, innerW, helpSz.height);
        curY = CGRectGetMaxY(self.detailHelp.frame) + (TARGET_OS_TV ? 18.0 : 12.0);
    } else {
        self.detailHelp.hidden = YES;
        curY += (TARGET_OS_TV ? 8.0 : 6.0);
    }

    self.detailDivider.frame = CGRectMake(rPadX, curY, innerW, 1.0);
    const CGFloat scrollY = curY + (TARGET_OS_TV ? 20.0 : 14.0);
    self.detailScroll.frame = CGRectMake(rPadX, scrollY, innerW, std::max(0.0, bodyH - scrollY - rPadY));

    [self revealSelectedRow];
}

- (void)switchToTab:(NSUInteger)index {
    if (_model->TabIndex() < _savedTabRows.size()) {
        _savedTabRows[_model->TabIndex()] = _model->RowIndex();
    }
    _editingNumber = false;
    _groupActive=false; _dropdown=-1;
    _model->SelectTab(index);
    if (index < _savedTabRows.size()) {
        _model->SelectRow(_savedTabRows[index]);
    }
    [self refreshAppearance];
    [self revealSelectedRow];
    [self.detailScroll setContentOffset:CGPointZero animated:NO];
}

- (void)changeTab:(UIButton*)button {
    [self switchToTab:button.tag];
}

- (void)closePanel {
    [self stopControllerInput];
    [self dismissViewControllerAnimated:NO completion:_close];
}

- (void)handleBackAction {
    if (_groupActive) { if (_dropdown>=0) _dropdown=-1; else _groupActive=false; [self refreshAppearance]; return; }
    if (_editingNumber) {
        _editingNumber = false;
        [self refreshAppearance];
        return;
    }
    if (_model->FocusPane() == Menu::Pane::Choices) {
        _model->SelectRow(_model->RowIndex());
        [self refreshAppearance];
        return;
    }
    [self closePanel];
}

- (void)revealSelectedRow {
    const NSUInteger index = _model->RowIndex();
    if (index >= std::size_t([self.categories numberOfRowsInSection:0]) || CGRectIsEmpty(self.categories.bounds)) return;
    [self.categories layoutIfNeeded];
    const CGRect row = [self.categories rectForRowAtIndexPath:[NSIndexPath indexPathForRow:index inSection:0]];
    const UIEdgeInsets insets = self.categories.adjustedContentInset;
    const CGFloat top = self.categories.contentOffset.y + insets.top;
    const CGFloat bottom = self.categories.contentOffset.y + CGRectGetHeight(self.categories.bounds) - insets.bottom;
    const CGFloat desired = CGRectGetMinY(row) < top ? CGRectGetMinY(row) - insets.top
        : CGRectGetMaxY(row) > bottom ? CGRectGetMaxY(row) + insets.bottom - CGRectGetHeight(self.categories.bounds)
        : self.categories.contentOffset.y;
    const CGFloat minimum = -insets.top;
    const CGFloat maximum = std::max(minimum, self.categories.contentSize.height + insets.bottom - CGRectGetHeight(self.categories.bounds));
    const CGFloat offset = std::clamp(desired, minimum, maximum);
    if (std::fabs(offset - self.categories.contentOffset.y) > 0.5) {
        [self.categories setContentOffset:CGPointMake(0, offset) animated:NO];
    }
}

- (void)updateController:(CADisplayLink*)sender {
    const double elapsed = _lastInputTime ? std::min(sender.timestamp - _lastInputTime, 0.1) : 0;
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
    const bool rightPressed = held.Right && !_rightHeld;
    _confirmHeld = held.Confirm;
    _backHeld = held.Back;
    _leftHeld = held.Left;
    _rightHeld = held.Right;
    _suppressConfirm &= held.Confirm;
    _suppressBack &= held.Back;
    if (_suppressConfirm) held.Confirm = false;
    if (_suppressBack) held.Back = false;

    if (held.TabNext || held.TabPrevious) {
        _groupActive=false;
        _dropdown=-1;
    } else if ([self handleSectionInput:held time:sender.timestamp confirm:confirmPressed back:backPressed right:rightPressed]) {
        return;
    }

    if (pane == Menu::Pane::Categories) _model->SelectTab(tab);

    // Handle L / R tab switching with per-tab row memory
    if (!connected) _editingNumber = false;
    if (held.TabPrevious || held.TabNext) {
        if (tab < _savedTabRows.size()) _savedTabRows[tab] = row;
        _editingNumber = false;
    }

    // Handle Left returning from Choices pane to left bar (matching ReTuned SettingsNavigation)
    if (_model->FocusPane() == Menu::Pane::Choices && leftPressed) {
        _model->SelectRow(_model->RowIndex());
        held.Left = false;
    }

    if (_model->FocusPane() == Menu::Pane::Rows) {
        const Menu::Row* selected = _model->FocusedRow();
        if (_editingNumber) {
            if (confirmPressed || backPressed) {
                _editingNumber = false;
                _suppressConfirm = confirmPressed;
                _suppressBack = backPressed;
            }
            held.Up = held.Down = held.Confirm = held.Back = false;
            if (!_editingNumber) held.Left = held.Right = false;
        } else if (selected && selected->Enabled && selected->Kind == Menu::RowKind::Number &&
                   (confirmPressed || rightPressed)) {
            _editingNumber = true;
            held.Confirm = false;
            held.Left = held.Right = false;
        } else if (selected && selected->Enabled && selected->Kind == Menu::RowKind::Toggle) {
            if (leftPressed && selected->Value != 0) {
                [self writeRow:row value:0];
                held.Left = false;
            } else if (rightPressed && selected->Value == 0) {
                [self writeRow:row value:1];
                held.Right = false;
            } else {
                held.Left = held.Right = false;
            }
        } else if (selected && selected->Enabled && selected->Kind == Menu::RowKind::Choice && rightPressed) {
            _model->OpenChoices();
            held.Right = false;
            held.Left = false;
        } else {
            held.Left = held.Right = false;
        }
    }

    _model->Update(held, elapsed);
    if (!_model->IsOpen()) {
        [self closePanel];
        return;
    }

    const bool tabChanged = tab != _model->TabIndex();
    if (tabChanged && _model->TabIndex() < _savedTabRows.size()) {
        _model->SelectRow(_savedTabRows[_model->TabIndex()]);
    }
    const bool paneChanged = pane != _model->FocusPane();
    const bool focusChanged = row != _model->RowIndex() || choice != _model->ChoiceIndex();
    const int newValue = _model->FocusedRow() ? _model->FocusedRow()->Value : 0;

    if (focusChanged || tabChanged || paneChanged || (confirmPressed && _model->FocusedRow() && _model->FocusedRow()->Report) || status != _model->Status() ||
        value != newValue || previouslyFocused != _controllerFocus ||
        wasEditingNumber != _editingNumber) {
        if (_model->TabIndex() < _savedTabRows.size()) {
            _savedTabRows[_model->TabIndex()] = _model->RowIndex();
        }
        [self refreshAppearance];
        if (focusChanged || tabChanged || paneChanged) {
            [self revealSelectedRow];
            if (tabChanged || row != _model->RowIndex()) {
                [self.detailScroll setContentOffset:CGPointZero animated:NO];
            }
        }
    }

    if (_model->StatusIsError() && !self.presentedViewController) {
        [self showError:Text(_model->Status())];
        _model->SetStatus({}, false);
    }
}

#pragma mark - Left Pane Table (ReTuned SectionHeading / OptionBar / OptionToggleBar)

- (NSInteger)tableView:(UITableView*)table numberOfRowsInSection:(NSInteger)section {
    return _model->Doc().Tabs[_model->TabIndex()].Rows.size();
}

#if TARGET_OS_TV
- (BOOL)tableView:(UITableView*)table canFocusRowAtIndexPath:(NSIndexPath*)index {
    return NO;
}
#endif

- (CGFloat)tableView:(UITableView*)table heightForRowAtIndexPath:(NSIndexPath*)index {
    const auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index.row];
    const CGFloat s = MenuScale();
    if (row.Kind == Menu::RowKind::Heading) {
        const BOOL first = (index.row == 0);
        return (TARGET_OS_TV ? (first ? 46.0 : 62.0) : (first ? 28.0 : 40.0)) * s;
    }
    return (TARGET_OS_TV ? 78.0 : 54.0) * s;
}

- (UITableViewCell*)tableView:(UITableView*)table cellForRowAtIndexPath:(NSIndexPath*)index {
    ReMaskedOptionCell* cell = [table dequeueReusableCellWithIdentifier:@"Opt" forIndexPath:index];
    const auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index.row];
    if (row.Kind == Menu::RowKind::Heading) {
        cell.isHeadingRow = YES;
        cell.isToggleRow = NO;
        cell.showStripe = NO;
        cell.headingLabel.font = Font(12.0, true);
        cell.headingLabel.text = [Text(row.Key) uppercaseString];
        return cell;
    }

    const BOOL isSelected = (index.row == NSInteger(_model->RowIndex()));
    const BOOL leftActive = (_model->FocusPane() != Menu::Pane::Choices && !_editingNumber && !_groupActive);
    const BOOL isFocused = isSelected && _controllerFocus && leftActive;

    cell.isHeadingRow = NO;
    cell.isToggleRow = (row.Kind == Menu::RowKind::Toggle);
    cell.showStripe = isSelected && row.Enabled;

    if (!row.Enabled) {
        cell.cardView.backgroundColor = [BarIdle() colorWithAlphaComponent:0.55];
        cell.cardView.layer.borderWidth = isSelected ? 1.5 : 1.0;
        cell.cardView.layer.borderColor = (isSelected ? Muted() : [IdleBorder() colorWithAlphaComponent:0.18]).CGColor;
    } else if (isFocused) {
        cell.cardView.backgroundColor = BarFocused();
        cell.cardView.layer.borderWidth = 2.0;
        cell.cardView.layer.borderColor = AccentBright().CGColor;
    } else if (isSelected) {
        cell.cardView.backgroundColor = BarSelected();
        cell.cardView.layer.borderWidth = 2.0;
        cell.cardView.layer.borderColor = Accent().CGColor;
    } else {
        cell.cardView.backgroundColor = BarIdle();
        cell.cardView.layer.borderWidth = 1.0;
        cell.cardView.layer.borderColor = IdleBorder().CGColor;
    }

    cell.titleLabel.font = Font(15.0, isSelected);
    cell.titleLabel.text = Text(row.Key);
    cell.titleLabel.textColor = !row.Enabled ? [Muted() colorWithAlphaComponent:0.6]
                                             : (isSelected ? TextPrimary() : TextSoft());

    if (row.Kind == Menu::RowKind::Toggle) {
        cell.pillView.on = (row.Value != 0);
        cell.pillView.enabled = row.Enabled;
    } else {
        cell.valueLabel.font = Font(13.5, isSelected);
        NSString* trailing = @"";
        if (row.Kind == Menu::RowKind::Number) {
            trailing = Text(row.ValueText());
        } else if (row.Kind == Menu::RowKind::Choice) {
            const std::string val = row.ValueText();
            trailing = val.size() <= 18 ? Text(val) : @">";
        } else if (row.Kind == Menu::RowKind::Action) {
            trailing = @">";
        } else if (row.Kind == Menu::RowKind::Info) {
            const std::string val = row.DynamicText ? row.DynamicText() : row.Text;
            trailing = val.size() <= 20 ? Text(val) : @">";
        }
        cell.valueLabel.text = trailing;
        cell.valueLabel.textColor = !row.Enabled ? [Muted() colorWithAlphaComponent:0.5]
            : (isSelected ? AccentTitle() : Muted());
    }
    if (row.Report) {
        auto lines=row.Report();
        if (!lines.empty()) {
            NSTextAttachment* icon=[NSTextAttachment new];
            icon.image=[self trackerTile:lines.front().tile];
            CGFloat side=22*MenuScale();
            icon.bounds=CGRectMake(0,-4,side,side);
            NSMutableAttributedString* title=[[NSMutableAttributedString alloc] init];
            if(icon.image) [title appendAttributedString:[NSAttributedString attributedStringWithAttachment:icon]];
            [title appendAttributedString:[[NSAttributedString alloc] initWithString:Text("  "+row.Key)]];
            cell.titleLabel.attributedText=title;
            if(row.ReportMeter) cell.valueLabel.text=Text(lines.front().value);
        }
    }
    [cell setNeedsLayout];
    return cell;
}

- (void)tableView:(UITableView*)table didSelectRowAtIndexPath:(NSIndexPath*)index {
    const auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index.row];
    if (!row.Focusable()) return;
    _editingNumber = false;
    const BOOL alreadySelected = (index.row == NSInteger(_model->RowIndex()));
    _model->SelectRow(index.row);
    if (_model->TabIndex() < _savedTabRows.size()) _savedTabRows[_model->TabIndex()] = index.row;

    _groupActive=false;
    _dropdown=-1;
    if (!row.Children.empty() || row.Report) {
        _groupRow=0;
        [self refreshAppearance];
        [self.detailScroll setContentOffset:CGPointZero animated:NO];
        return;
    }
    // On touch, tapping a Toggle bar immediately flips it; tapping an already-selected Action runs it.
    if (row.Enabled && row.Kind == Menu::RowKind::Toggle) {
        [self writeRow:index.row value:(row.Value != 0 ? 0 : 1)];
        return;
    }
    if (alreadySelected && row.Enabled && row.Kind == Menu::RowKind::Action && row.Activate) {
        [self triggerActionAtRow:index.row];
        return;
    }
    [self refreshAppearance];
    [self.detailScroll setContentOffset:CGPointZero animated:NO];
}

#pragma mark - Right Pane Live Detail Builder (ReTuned DetailHeader + Interactive Controls)

- (UIImage*)trackerTile:(int)tile {
    if(tile<0 || tile>143 || !self.trackerCartridge) return nil;
    static NSURL* source;
    static UIImage* atlas;
    static NSCache<NSNumber*,UIImage*>* tiles;
    if(![source isEqual:self.trackerCartridge] || !atlas) {
        source=self.trackerCartridge;
        tiles=[NSCache new];
        NSData* pixels=ReMaskedTrackerPixels(source);
        if(!pixels) return nil;
        CGDataProviderRef provider=CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
        CGColorSpaceRef space=CGColorSpaceCreateDeviceRGB();
        CGImageRef image=CGImageCreate(512,512,8,32,2048,space,kCGImageAlphaLast,provider,nullptr,false,kCGRenderingIntentDefault);
        atlas=image?[UIImage imageWithCGImage:image]:nil;
        if(image) CGImageRelease(image);
        CGColorSpaceRelease(space);CGDataProviderRelease(provider);
    }
    if(!atlas) return nil;
    UIImage* cached=[tiles objectForKey:@(tile)];
    if(cached) return cached;
    CGImageRef crop=CGImageCreateWithImageInRect(atlas.CGImage,CGRectMake(tile%12*42,tile/12*42,42,42));
    UIImage* result=crop?[UIImage imageWithCGImage:crop]:nil;
    if(crop) CGImageRelease(crop);
    if(result) [tiles setObject:result forKey:@(tile)];
    return result;
}

#include "SettingsGroups.inc"

- (void)rebuildDetailPane {
    [_dropdownBackdrop removeFromSuperview];
    _dropdownBackdrop=nil; _choicePopup=nil;
    for (UIView* v in [self.detailStack.arrangedSubviews copy]) {
        [self.detailStack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
    self.activeSlider = nil;
    self.activeSliderValue = nil;

    const auto* row = _model->FocusedRow();
    if (!row) {
        self.detailTitle.text = @"";
        self.detailHelp.text = @"";
        return;
    }

    const NSInteger rowIdx = NSInteger(_model->RowIndex());
    self.detailTitle.font = Font(18.5, true);
    self.detailTitle.text = Text(row->Key);
    self.detailHelp.font = Font(13.5, false);
    self.detailHelp.text = row->Report && row->Help.empty() ? @"Swipe to scroll. With a controller, press Right and use Up or Down." : Text(FallbackHelp(*row));

    const CGFloat cardH = (TARGET_OS_TV ? 70.0 : 48.0) * MenuScale();
    __weak ReMaskedSettingsPanel* weakSelf = self;

    if (!row->Children.empty() || row->Report) {
        [self drawSection:*row];
        return;
    }

    switch (row->Kind) {
    case Menu::RowKind::Toggle: {
        UIControl* card = [UIControl new];
        card.backgroundColor = row->Enabled ? BarIdle() : [BarIdle() colorWithAlphaComponent:0.5];
        card.layer.cornerRadius = 12.0;
        card.layer.borderWidth = 1.0;
        card.layer.borderColor = IdleBorder().CGColor;
        card.enabled = row->Enabled;
        [card.heightAnchor constraintEqualToConstant:cardH].active = YES;

        UILabel* lbl = [UILabel new];
        lbl.text = row->Value != 0 ? @"Enabled" : @"Disabled";
        lbl.font = Font(15.0, true);
        lbl.textColor = row->Enabled ? TextPrimary() : Muted();
        lbl.translatesAutoresizingMaskIntoConstraints = NO;
        [card addSubview:lbl];

        ReMaskedTogglePill* pill = [ReMaskedTogglePill new];
        pill.on = row->Value != 0;
        pill.enabled = row->Enabled;
        pill.translatesAutoresizingMaskIntoConstraints = NO;
        [card addSubview:pill];

        const CGFloat pillW = (TARGET_OS_TV ? 140.0 : 86.0) * MenuScale();
        const CGFloat pillH = (TARGET_OS_TV ? 44.0 : 28.0) * MenuScale();
        [NSLayoutConstraint activateConstraints:@[
            [lbl.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:18.0],
            [lbl.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
            [pill.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-16.0],
            [pill.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
            [pill.widthAnchor constraintEqualToConstant:pillW],
            [pill.heightAnchor constraintEqualToConstant:pillH],
            [lbl.trailingAnchor constraintLessThanOrEqualToAnchor:pill.leadingAnchor constant:-12.0]
        ]];
#if !TARGET_OS_TV
        const int nextVal = row->Value != 0 ? 0 : 1;
        [card addAction:[UIAction actionWithHandler:^(__kindof UIAction*) {
            [weakSelf writeRow:rowIdx value:nextVal];
        }] forControlEvents:UIControlEventTouchUpInside];
#endif
        [self.detailStack addArrangedSubview:card];
        break;
    }

    case Menu::RowKind::Number: {
        // ReTuned SliderRow: label left + live accent value right above thick rounded pill track.
        UIStackView* topLine = [UIStackView new];
        topLine.axis = UILayoutConstraintAxisHorizontal;
        topLine.alignment = UIStackViewAlignmentCenter;
        UILabel* leftLbl = [UILabel new];
        leftLbl.text = Text(row->Key);
        leftLbl.font = Font(15.0, false);
        leftLbl.textColor = TextSoft();
        UILabel* valLbl = [UILabel new];
        valLbl.text = Text(row->ValueText());
        valLbl.font = Font(16.0, true);
        valLbl.textColor = _editingNumber ? AccentBright() : AccentTitle();
        valLbl.textAlignment = NSTextAlignmentRight;
        [valLbl setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
        [topLine addArrangedSubview:leftLbl];
        [topLine addArrangedSubview:valLbl];
        self.activeSliderValue = valLbl;
        [self.detailStack addArrangedSubview:topLine];

        ReMaskedSliderBar* bar = [ReMaskedSliderBar new];
        bar.minimumValue = row->Minimum;
        bar.maximumValue = row->Maximum;
        bar.value = row->Value;
        bar.step = std::max(1, row->Step);
        bar.enabled = row->Enabled;
        bar.editing = _editingNumber;
        bar.onValueChanged = ^(int v) {
            [weakSelf writeRow:rowIdx value:v];
        };
        [bar.heightAnchor constraintEqualToConstant:(TARGET_OS_TV ? 46.0 : 32.0) * MenuScale()].active = YES;
        self.activeSlider = bar;
        [self.detailStack addArrangedSubview:bar];

        if (_controllerFocus && row->Enabled) {
            UILabel* modeHint = [UILabel new];
            modeHint.font = Font(12.5, _editingNumber);
            modeHint.textColor = _editingNumber ? AccentTitle() : Muted();
            modeHint.text = _editingNumber
                ? @"Editing value — use ← / → to adjust, press A or B when finished."
                : @"Press A or → to enter edit mode and adjust with ← / →.";
            modeHint.numberOfLines = 0;
            [self.detailStack addArrangedSubview:modeHint];
        }

        if (row->DefaultValue) {
            const int defaultVal = *row->DefaultValue;
            UIButton* resetBtn = [self makeActionCard:@"Reset to default"
                                             trailing:@""
                                              enabled:row->Enabled && row->Value != defaultVal
                                               accent:NO
                                               height:cardH * 0.9
                                               action:^{ [weakSelf writeRow:rowIdx value:defaultVal]; }];
            [self.detailStack addArrangedSubview:resetBtn];
        }
        break;
    }

    case Menu::RowKind::Choice: {
        const BOOL inChoices = (_model->FocusPane() == Menu::Pane::Choices);

        // Optional preview image strip (e.g. App Icons)
        if (!row->ChoiceImages.empty()) {
            UIStackView* icons = [UIStackView new];
            icons.axis = UILayoutConstraintAxisHorizontal;
            icons.distribution = UIStackViewDistributionFillEqually;
            icons.spacing = TARGET_OS_TV ? 14.0 : 8.0;
            for (std::size_t i = 0; i < row->ChoiceImages.size(); ++i) {
                const BOOL chosen = (row->Value == int(i));
                const BOOL focusedTile = inChoices && (_model->ChoiceIndex() == i);
                const BOOL avail = row->Enabled && (!row->ChoiceAvailable || row->ChoiceAvailable(int(i)));
                UIButton* tile = [UIButton buttonWithType:UIButtonTypeCustom];
                [tile setImage:[UIImage imageNamed:Text(row->ChoiceImages[i])] forState:UIControlStateNormal];
                tile.imageView.contentMode = UIViewContentModeScaleAspectFit;
                tile.clipsToBounds = YES;
                tile.backgroundColor = focusedTile ? BarFocused() : (chosen ? BarSelected() : BarIdle());
                tile.layer.cornerRadius = 12.0;
                tile.layer.borderWidth = (focusedTile || chosen) ? 2.5 : 1.0;
                tile.layer.borderColor = focusedTile ? AccentBright().CGColor : (chosen ? Accent().CGColor : IdleBorder().CGColor);
                tile.enabled = avail;
                [tile.heightAnchor constraintEqualToAnchor:tile.widthAnchor].active = YES;
#if !TARGET_OS_TV
                [tile addAction:[UIAction actionWithHandler:^(__kindof UIAction*) {
                    [weakSelf writeRow:rowIdx value:int(i)];
                }] forControlEvents:UIControlEventTouchUpInside];
#endif
                [icons addArrangedSubview:tile];
            }
            [self.detailStack addArrangedSubview:icons];
        }

        // Always display all choices immediately as ReTuned ChoiceBars!
        for (std::size_t i = 0; i < row->Choices.size(); ++i) {
            const BOOL active = (row->Value == int(i));
            const BOOL focusedChoice = inChoices && (_model->ChoiceIndex() == i);
            const BOOL avail = row->Enabled && (!row->ChoiceAvailable || row->ChoiceAvailable(int(i)));

            UIControl* card = [UIControl new];
            card.layer.cornerRadius = 12.0;
            card.enabled = avail;
            if (!avail) {
                card.backgroundColor = [BarIdle() colorWithAlphaComponent:0.45];
                card.layer.borderWidth = 1.0;
                card.layer.borderColor = [IdleBorder() colorWithAlphaComponent:0.2].CGColor;
            } else if (focusedChoice) {
                card.backgroundColor = BarFocused();
                card.layer.borderWidth = 2.0;
                card.layer.borderColor = AccentBright().CGColor;
            } else if (active) {
                card.backgroundColor = BarSelected();
                card.layer.borderWidth = 2.0;
                card.layer.borderColor = Accent().CGColor;
            } else {
                card.backgroundColor = BarIdle();
                card.layer.borderWidth = 1.0;
                card.layer.borderColor = IdleBorder().CGColor;
            }
            [card.heightAnchor constraintEqualToConstant:cardH].active = YES;

            UILabel* nameLbl = [UILabel new];
            nameLbl.text = Text(row->Choices[i]);
            nameLbl.font = Font(14.5, active || focusedChoice);
            nameLbl.textColor = !avail ? [Muted() colorWithAlphaComponent:0.5]
                                       : ((active || focusedChoice) ? TextPrimary() : TextSoft());
            nameLbl.lineBreakMode = NSLineBreakByTruncatingTail;
            nameLbl.translatesAutoresizingMaskIntoConstraints = NO;
            [card addSubview:nameLbl];

            UILabel* badgeLbl = [UILabel new];
            badgeLbl.text = active ? @"ACTIVE" : @"";
            badgeLbl.font = Font(11.5, true);
            badgeLbl.textColor = AccentTitle();
            badgeLbl.textAlignment = NSTextAlignmentRight;
            badgeLbl.translatesAutoresizingMaskIntoConstraints = NO;
            [badgeLbl setContentCompressionResistancePriority:UILayoutPriorityRequired
                                                      forAxis:UILayoutConstraintAxisHorizontal];
            [card addSubview:badgeLbl];

            [NSLayoutConstraint activateConstraints:@[
                [nameLbl.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:18.0],
                [nameLbl.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
                [badgeLbl.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-18.0],
                [badgeLbl.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
                [nameLbl.trailingAnchor constraintLessThanOrEqualToAnchor:badgeLbl.leadingAnchor constant:-10.0]
            ]];

#if !TARGET_OS_TV
            const int chosenIdx = int(i);
            [card addAction:[UIAction actionWithHandler:^(__kindof UIAction*) {
                [weakSelf writeRow:rowIdx value:chosenIdx];
            }] forControlEvents:UIControlEventTouchUpInside];
#endif
            [self.detailStack addArrangedSubview:card];
        }

        // Keep focused choice scrolled into view when navigating on controller
        if (inChoices && _model->ChoiceIndex() < self.detailStack.arrangedSubviews.count) {
            const NSUInteger offsetIdx = row->ChoiceImages.empty() ? _model->ChoiceIndex() : (_model->ChoiceIndex() + 1);
            if (offsetIdx < self.detailStack.arrangedSubviews.count) {
                UIView* target = self.detailStack.arrangedSubviews[offsetIdx];
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self.detailScroll layoutIfNeeded];
                    [self.detailScroll scrollRectToVisible:CGRectInset(target.frame, 0, -12) animated:NO];
                });
            }
        }
        break;
    }

    case Menu::RowKind::Action: {
        UIButton* btn = [self makeActionCard:Text(row->Key)
                                    trailing:@"›"
                                     enabled:row->Enabled
                                      accent:YES
                                      height:cardH
                                      action:^{ [weakSelf triggerActionAtRow:rowIdx]; }];
        [self.detailStack addArrangedSubview:btn];
        break;
    }

    case Menu::RowKind::Info: {
        UIView* card = [UIView new];
        card.backgroundColor = BarIdle();
        card.layer.cornerRadius = 12.0;
        card.layer.borderWidth = 1.0;
        card.layer.borderColor = IdleBorder().CGColor;
        UILabel* val = [UILabel new];
        val.text = Text(row->DynamicText ? row->DynamicText() : row->Text);
        val.font = Font(15.0, true);
        val.textColor = TextPrimary();
        val.numberOfLines = 0;
        val.translatesAutoresizingMaskIntoConstraints = NO;
        [card addSubview:val];
        [NSLayoutConstraint activateConstraints:@[
            [val.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:18.0],
            [val.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-18.0],
            [val.topAnchor constraintEqualToAnchor:card.topAnchor constant:14.0],
            [val.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-14.0]
        ]];
        [self.detailStack addArrangedSubview:card];
        break;
    }

    case Menu::RowKind::Heading:
        break;
    }
}

- (UIButton*)makeActionCard:(NSString*)title
                   trailing:(NSString*)trailing
                    enabled:(BOOL)enabled
                     accent:(BOOL)accent
                     height:(CGFloat)height
                     action:(void (^)(void))action {
    UIButton* btn = [UIButton buttonWithType:UIButtonTypeCustom];
    btn.enabled = enabled;
    btn.layer.cornerRadius = 12.0;
    btn.backgroundColor = !enabled ? [BarIdle() colorWithAlphaComponent:0.45] : (accent ? BarSelected() : BarIdle());
    btn.layer.borderWidth = (enabled && accent) ? 2.0 : 1.0;
    btn.layer.borderColor = !enabled ? [IdleBorder() colorWithAlphaComponent:0.2].CGColor
                                     : (accent ? Accent().CGColor : IdleBorder().CGColor);
    [btn.heightAnchor constraintEqualToConstant:height].active = YES;

    UILabel* lbl = [UILabel new];
    lbl.text = title;
    lbl.font = Font(15.0, accent);
    lbl.textColor = enabled ? TextPrimary() : [Muted() colorWithAlphaComponent:0.5];
    lbl.userInteractionEnabled = NO;
    lbl.translatesAutoresizingMaskIntoConstraints = NO;
    [btn addSubview:lbl];

    UILabel* chev = [UILabel new];
    chev.text = trailing;
    chev.textAlignment=NSTextAlignmentRight;
    chev.font = Font(17.0, true);
    chev.textColor = enabled ? AccentTitle() : Muted();
    chev.userInteractionEnabled = NO;
    chev.translatesAutoresizingMaskIntoConstraints = NO;
    [btn addSubview:chev];

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:btn.leadingAnchor constant:18.0],
        [lbl.centerYAnchor constraintEqualToAnchor:btn.centerYAnchor],
        [chev.trailingAnchor constraintEqualToAnchor:btn.trailingAnchor constant:-18.0],
        [chev.centerYAnchor constraintEqualToAnchor:btn.centerYAnchor],
        [lbl.trailingAnchor constraintLessThanOrEqualToAnchor:chev.leadingAnchor constant:-10.0]
    ]];

#if !TARGET_OS_TV
    [btn addAction:[UIAction actionWithHandler:^(__kindof UIAction*) {
        if (action) action();
    }] forControlEvents:UIControlEventTouchUpInside];
#endif
    return btn;
}

#pragma mark - Actions & Refresh

- (void)writeRow:(NSInteger)index value:(int)value {
    _model->SelectRow(index);
    auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index];
    if (!row.Enabled || !row.Write) return;
    const auto result = row.Write(value);
    _model->Refresh();
    [self refreshAppearance];
    if (result.Error) [self showError:Text(result.Message)];
}

- (void)triggerActionAtRow:(NSInteger)index {
    _model->SelectRow(index);
    auto& row = _model->Doc().Tabs[_model->TabIndex()].Rows[index];
    if (!row.Enabled) return;

    if (!row.Activate) return;
    const auto result = row.Activate();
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
    const BOOL choosing = (_model->FocusPane() == Menu::Pane::Choices);
    self.titleLabel.font = Font(19.0, true);
    self.headerHintLabel.font = Font(12.5, false);
    self.headerHintLabel.text = _groupActive ? @"↑ / ↓ Move     ← / → Adjust     A Select     B Back" : _editingNumber
        ? @"← / →: Adjust     A: Done     B: Back"
        : choosing
        ? @"↑ / ↓: Choose     A: Select     ← / B: Back"
        : @"L / R: Tabs     Stick / D-pad: Move     Right / A: Edit     B: Back";

    [self.back setTitle:(_inGame && !choosing && !_editingNumber && !_groupActive) ? @"Resume" : @"Back"
               forState:UIControlStateNormal];
    self.back.titleLabel.font = Font(14.5, true);

    for (UIButton* button in self.tabs.arrangedSubviews) {
        const BOOL sel = (button.tag == NSInteger(_model->TabIndex()));
        button.selected = sel;
#if TARGET_OS_TV
        button.highlighted = NO;
        [button setNeedsDisplay];
#endif
        button.titleLabel.font = Font(14.5, sel);
    }

    [self.categories reloadData];
    [self rebuildDetailPane];
    [self.view setNeedsLayout];
    [self.view layoutIfNeeded];
    [self revealSelectedRow];
}

- (void)showError:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Settings"
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

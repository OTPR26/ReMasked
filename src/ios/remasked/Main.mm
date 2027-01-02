#import <CommonCrypto/CommonDigest.h>
#import <UIKit/UIKit.h>
#import <MetalKit/MetalKit.h>
#import <GameController/GameController.h>
#include <TargetConditionals.h>
#if !TARGET_OS_TV
#import <CoreMotion/CoreMotion.h>
#endif
#import <AVFoundation/AVFoundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "RetroVideo.h"
#include "EuropeanSetup.h"
#include "drive_data.h"
#if TARGET_OS_TV && defined(REMASKED_TV_CLOUD_CONTAINER)
#include "TVSaveSync.h"
#endif
#include "AzaharTouchHost.h"
#include "RemaskedTouchBridge.h"
#include "RemaskedSettingsBridge.h"
#include "RemaskedController.h"
#import "SettingsPanel.h"
#include "mm3d/gyro_filter.h"
#include "mm3d/touch_hud.h"
#include "mm3d/simple_cheats.h"
#include "mm3d/translation_pack.h"
#include "touch_controls.h"
#include "portrait_layout.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <string>
#include <vector>
#include <utility>
#include <cmath>
#include <cstring>
#include <memory>
#include <os/log.h>
#import <objc/message.h>

static RetroVideo video;
static retro_hw_render_callback hardware{};
static retro_hw_render_context_negotiation_interface_vulkan negotiation{};
static std::map<std::string, std::string> options;
static std::string dataDirectory;
static RemaskedGameSettings gameSettings;
static bool optionsChanged;
static bool touchControlsEnabled = true;
static bool touchVibration;
static bool landscapeArtwork = true;
static MTKView* airPlayScreen;
static bool airPlayDual;
enum class AirPlayMode { SingleScreen, TopScreen };
static NSInteger motionSource = 1;
static bool invertMotionX, invertMotionY;
namespace Controller = ReMaskedController;
static Controller::Assignments controllerAssignments;
static int movementDeadZone, cameraDeadZone, triggerDeadZone;
static float gyroSensitivityX = 1.f;
static float gyroSensitivityY = 1.f;
static int gyroDeadzonePercent = 10;
static bool gyroAutoZero = true;
static std::array<MM3D::GyroFilter::Conditioner, 2> motionConditioners;
static double lastMotionSampleTime = 0.0;
constexpr std::array PictureAspects{RemaskedNativeAspect, 16.f / 9.f, 21.f / 9.f};
constexpr int DefaultPictureAspect = TARGET_OS_TV ? 1 : 0;

static NSString* PreferenceKey(const char* key) {
    return [@"ReMasked.Azahar." stringByAppendingString:@(key)];
}

static bool EuropeanPreview = false;

static int Preference(const char* key, int fallback) {
#if TARGET_OS_TV
    if (std::string_view(key) == "ICloudDriveEnabled" || std::string_view(key) == "TouchVisible") return 0;
    if (std::string_view(key) == "MotionSource" || std::string_view(key) == "MotionDevice") fallback = 2;
#endif
    if (EuropeanPreview && std::string_view(key) == "ICloudDriveEnabled") return 0;
    NSNumber* value = [NSUserDefaults.standardUserDefaults objectForKey:PreferenceKey(key)];
    return value ? value.intValue : fallback;
}

static void SavePreference(const char* key, int value) {
    [NSUserDefaults.standardUserDefaults setInteger:value forKey:PreferenceKey(key)];
}

static std::string ControllerPreference(const Controller::Binding& binding) {
    return "Controller." + std::string(binding.key);
}

static constexpr UIControlEvents LauncherActivation =
    TARGET_OS_TV ? UIControlEventPrimaryActionTriggered : UIControlEventTouchUpInside;

static std::string HudPreference(unsigned part, const char* property) {
    return "Hud." + std::string(MM3D::HudAdjustments::Keys[part]) + "." + property;
}

static void LoadGamePreferences() {
    for (unsigned pose = 0; pose < gameSettings.title.size(); ++pose)
        for (unsigned axis = 0; axis < gameSettings.title[pose].size(); ++axis) {
            const auto key = "Title." + std::to_string(pose) + "." + std::to_string(axis);
            gameSettings.title[pose][axis] =
                Preference(key.c_str(), std::lround(RemaskedGameSettings{}.title[pose][axis] * 100)) / 100.f;
        }
    gameSettings.hudSize = Preference("HudSize", 0);
    gameSettings.hudOpacity = Preference("HudOpacity", 100);
    for (unsigned part = 0; part < gameSettings.hudParts.size(); ++part) {
        gameSettings.hudParts[part] = {Preference(HudPreference(part, "Size").c_str(), 0),
            Preference(HudPreference(part, "X").c_str(), 0),
            Preference(HudPreference(part, "Y").c_str(), 0)};
    }
    gameSettings.magicHeight = Preference("HudMagicHeight", 0);
    gameSettings.heartSpacing = Preference("HudHeartSpacing", 0);
    gameSettings.hideMenuPrompts = Preference("HideItemMenuPrompts", 0);
    gameSettings.singleScreenInstructions = !EuropeanPreview && Preference("SingleScreenInstructions", 1);
    gameSettings.controllerNeutralItemPrompts = !EuropeanPreview && Preference("ControllerNeutralItemPrompts", 1);
    gameSettings.disableTatlReminders = Preference("TatlRemindersOff", 0);
    gameSettings.muteMusic = Preference("MuteMusic", 0);
    gameSettings.disableLowHealthBeep = Preference("LowHealthBeepOff", 0);
    auto& gameplay = gameSettings.gameplay;
    gameplay.disableBomberApproach = Preference("BomberApproachOff", 0);
    gameplay.swordActivateOwls = Preference("SwordActivateOwls", 0);
    gameplay.classicDoubleTime = !EuropeanPreview && Preference("ClassicDoubleTime", 0);
    gameplay.fastTime = Preference("FastTime", 0);
    gameplay.stopTimeInDungeons = Preference("StopTimeInDungeons", 0);
    gameplay.dialogueSpeed = std::clamp(Preference("DialogueSpeed", 0), 0, 2);
    gameplay.cycleArrows = Preference("CycleArrows", 0);
    gameplay.rollDash = Preference("RollDash", 0);
    gameplay.swimBurst = Preference("SwimBurst", 0);
    gameplay.climbHop = Preference("ClimbHop", 0);
    gameplay.damageMultiplier = Preference("DamageMultiplier", 1);
    gameplay.weakerEnhancedDefense = Preference("WeakerEnhancedDefense", 0);
    gameplay.disableHeartDrops = Preference("HeartDropsOff", 0);
    gameplay.disableRupeeDrops = Preference("RupeeDropsOff", 0);
    gameplay.disableFairyDrops = Preference("FairyDropsOff", 0);
    gameplay.disableMagicDrops = Preference("MagicDropsOff", 0);
    gameplay.disableAmmoPickups = Preference("AmmoPickupsOff", 0);
    gameplay.loseRupeesOnDeath = Preference("LoseRupeesOnDeath", 0);
    gameplay.endWorldOnDeath = Preference("EndWorldOnDeath", 0);
    gameplay.advanceTimeOnDeath = Preference("AdvanceTimeOnDeath", 0);
    gameplay.doubleShopPrices = !EuropeanPreview && Preference("DoubleShopPrices", 0);
    gameplay.classicSaving = !EuropeanPreview && Preference("ClassicSaving", 0);
    gameplay.redPotionHearts = Preference("RedPotionHearts", 20);
    gameplay.bluePotionHearts = Preference("BluePotionHearts", 20);
    gameplay.bottledFairyHearts = Preference("BottledFairyHearts", 10);
    constexpr const char* speedKeys[]{"WalkingSpeed", "ClimbingSpeed", "SwimmingSpeed"};
    for (unsigned i = 0; i < gameSettings.speed.size(); ++i)
        gameSettings.speed[i] = Preference(speedKeys[i], 100) / 100.f;
    gameSettings.cameraDistance = Preference("CameraDistance", 100) / 100.f;
    touchControlsEnabled = Preference("TouchVisible", 1);
    touchVibration = Preference("TouchVibration", 0);
    landscapeArtwork = Preference("LandscapeArtwork", 1);
    motionSource = Preference("MotionSource", TARGET_OS_TV ? 2 : 3);
    invertMotionX = Preference("InvertMotionX", 0);
    invertMotionY = Preference("InvertMotionY", 0);
    for (unsigned i = 0; i < controllerAssignments.size(); ++i) {
        const auto& binding = Controller::Bindings[i];
        controllerAssignments[i] = static_cast<Controller::Button>(
            std::clamp(Preference(ControllerPreference(binding).c_str(), binding.defaultButton),
                       0, int(Controller::Count) - 1));
    }
    movementDeadZone = std::clamp(Preference("MovementStickDeadZone", 0), 0, 50);
    cameraDeadZone = std::clamp(Preference("CameraStickDeadZone", 0), 0, 50);
    triggerDeadZone = std::clamp(Preference("TriggerDeadZone", 0), 0, 50);
    const int legacyGyro = std::clamp(Preference("GyroSensitivity", 100), 25, 400);
    gyroSensitivityX = std::clamp(Preference("GyroSensitivityX", legacyGyro), 25, 400) / 100.f;
    gyroSensitivityY = std::clamp(Preference("GyroSensitivityY", legacyGyro), 25, 400) / 100.f;
    gyroDeadzonePercent = std::clamp(Preference("GyroDeadzone", 10), 0, 50);
    gyroAutoZero = Preference("GyroAutoZero", 1) != 0;
}

static bool VerifiedTimingPatch(NSData* bytes) {
    if (bytes.length != 2474) return false;
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes.bytes, (CC_LONG)bytes.length, digest);
    const unsigned char expected[] = {
        0x22,0x9f,0xca,0xd9,0x40,0xed,0x1a,0xcd,0x8b,0x19,0xd0,0x8d,0x80,0x3d,0xed,0xda,
        0x71,0xff,0x94,0x6b,0xc0,0x62,0xf0,0x88,0xc1,0x4c,0xef,0x96,0x1c,0xa2,0xa2,0xa0};
    return memcmp(digest, expected, sizeof(expected)) == 0;
}

constexpr int MaxInternalResolutionScale = 6;
constexpr int DefaultResolutionPreference = TARGET_OS_TV ? 2 : 0;
#if TARGET_OS_TV

static NSURL* TVTestContent() {
    return [NSBundle.mainBundle.resourceURL URLByAppendingPathComponent:@"LocalTestContent" isDirectory:YES];
}

static NSURL* TVTexturePack() {
    return [TVTestContent() URLByAppendingPathComponent:@"HenrikoMobile" isDirectory:YES];
}

static bool TVPresentationReady(NSURL* root) {
    NSURL* mods = [root URLByAppendingPathComponent:@"Azahar/load/mods/0004000000125500"];
    for (NSString* member in @[@"code.bps", @"exheader.bin", @"romfs/layout/Joker.Main.gar",
                              @"romfs/layout/Joker.Main.New.gar", @"romfs/layout/Joker.Main.Play.gar",
                              @"romfs/layout/Joker.Main.Play.SubMenu.gar", @"romfs/layout/Joker.gar",
                              @"romfs/layout/Joker.mfpj"])
        if (![NSFileManager.defaultManager fileExistsAtPath:[mods URLByAppendingPathComponent:member].path])
            return false;
    return true;
}

#endif

static bool DefaultCustomTextures() {
#if TARGET_OS_TV
    return [NSFileManager.defaultManager fileExistsAtPath:[TVTexturePack() URLByAppendingPathComponent:@"pack.json"].path];
#else
    return true;
#endif
}
static constexpr std::array GameLanguages{"English", "French", "Spanish", "German", "Italian"};
static constexpr std::array GameLanguagePreferences{0, 2, 3, 4, 5};

static size_t GameLanguageCount() { return EuropeanPreview ? GameLanguages.size() : 3; }

static int GameLanguageChoice() {
    const auto stored = Preference("GameLanguage", 0);
    const auto end = GameLanguagePreferences.begin() + GameLanguageCount();
    const auto found = std::find(GameLanguagePreferences.begin(), end, stored);
    return found == end ? 0 : int(found - GameLanguagePreferences.begin());
}

static void UpdateGraphicsOptions() {
    const auto toggle = [](const char* key) { return Preference(key, 1) ? "enabled" : "disabled"; };
    const std::array filters{"none", "Bicubic", "ScaleForce", "xBRZ", "MMPX"};
    options["citra_language_value"] = GameLanguages[GameLanguageChoice()];
    options["citra_resolution_factor"] = std::to_string(std::clamp(Preference("Resolution", DefaultResolutionPreference), 0, MaxInternalResolutionScale - 1) + 1);
    options["citra_texture_filter"] = filters[std::clamp(Preference("TextureFilter", 0), 0, 4)];
#if TARGET_OS_TV
    // The ReMasked HUD is independent of the optional environment textures.
    options["citra_custom_textures"] = "enabled";
#else
    options["citra_custom_textures"] = Preference("CustomTextures", DefaultCustomTextures()) ? "enabled" : "disabled";
#endif
    options["citra_use_disk_shader_cache"] = toggle("ShaderCache");
    optionsChanged = true;
}

static std::atomic<uint16_t> touchButtons;
static MM3D::TouchHud::State touchHud;
static CGRect touchPicture = CGRectZero;
static CGRect bottomPicture = CGRectNull;
static int16_t bottomTouchX, bottomTouchY;
static bool bottomTouchPressed;
static RemaskedPictureSettings pictureSettings;
static std::atomic<int16_t> moveX, moveY, lookX, lookY;
static std::atomic<bool> touchPictograph;
static bool pictographStickHeld;
static dispatch_block_t touchSettings;
static void (^presentKeyboardPrompt)(NSString* title, NSString* initial, int maxLength,
                                     int buttonConfig,
                                     void (*submit)(void* context, const char* text, int button),
                                     void* context);
#if !TARGET_OS_TV
static CMMotionManager* motion;
static std::atomic<int> motionOrientation;
#endif

static std::array<std::array<double, 3>, 2> motionCalibration;

static NSString* motionCalibrationKey(bool external) {
    return PreferenceKey(external ? "ExternalMotionBias" : "DeviceMotionBias");
}

static void loadMotionCalibration() {
    for (unsigned source = 0; source < motionCalibration.size(); ++source) {
        NSArray<NSNumber*>* values = [NSUserDefaults.standardUserDefaults arrayForKey:motionCalibrationKey(source == 1)];
        if (values.count != 3) continue;
        for (unsigned axis = 0; axis < 3; ++axis)
            motionCalibration[source][axis] = values[axis].doubleValue;
    }
}

static void startDeviceMotion() {
#if !TARGET_OS_TV
    if (!motion) {
        motion = [CMMotionManager new];
        motion.deviceMotionUpdateInterval = .01;
    }
    if (motion.deviceMotionAvailable && !motion.deviceMotionActive) [motion startDeviceMotionUpdates];
#endif
}

static GCMotion* controllerMotion(GCController* controller) {
    GCMotion* sensors = controller.motion;
    if (!sensors.hasRotationRate) return nil;
    if (sensors.sensorsRequireManualActivation && !sensors.sensorsActive) sensors.sensorsActive = YES;
    return sensors;
}
static std::string coreMessage;
static AVAudioEngine* audioEngine;
static AVAudioPlayerNode* audioPlayer;
static AVAudioFormat* audioFormat;

static int16_t axis(float value) { return int16_t(std::clamp(value,-1.f,1.f)*32767); }

static GCController* gameplayController() {
    if (GCController.current.extendedGamepad) return GCController.current;
    for (GCController* controller in GCController.controllers)
        if (controller.extendedGamepad) return controller;
    return nil;
}

namespace Menu = Oot3dNativeGame::Menu;
#include "AppleSaveTools.h"

static std::optional<Menu::Input> menuControllerInput() {
    GCExtendedGamepad* pad = gameplayController().extendedGamepad;
    if (!pad) return {};
    const float x = pad.leftThumbstick.xAxis.value, y = pad.leftThumbstick.yAxis.value;
    const bool vertical = std::abs(y) >= std::abs(x);
    return Menu::Input{
        .Up = bool(pad.dpad.up.pressed) || (vertical && y > .55f),
        .Down = bool(pad.dpad.down.pressed) || (vertical && y < -.55f),
        .Left = bool(pad.dpad.left.pressed) || (!vertical && x < -.55f),
        .Right = bool(pad.dpad.right.pressed) || (!vertical && x > .55f),
        .Confirm = bool(pad.buttonA.pressed),
        .Back = bool(pad.buttonB.pressed),
        .TabPrevious = bool(pad.leftShoulder.pressed),
        .TabNext = bool(pad.rightShoulder.pressed)};
}

static Menu::Row PreferenceRow(std::string key, std::string label, int fallback, int minimum,
                               int maximum, std::function<void()> apply = {},
                               std::function<std::string(int)> format = {}) {
    Menu::Row row;
    row.Kind = Menu::RowKind::Number;
    row.Key = std::move(label);
    row.Minimum = minimum;
    row.Maximum = maximum;
    row.Format = std::move(format);
    row.Read = [=] { return std::clamp(Preference(key.c_str(), fallback), minimum, maximum); };
    row.Write = [=](int value) {
        SavePreference(key.c_str(), std::clamp(value, minimum, maximum));
        if (apply) apply();
        return Menu::WriteResult{};
    };
    return row;
}

static Menu::Row PreferenceToggle(std::string key, std::string label, bool initial,
                                  std::function<void()> apply = {}) {
    auto row = PreferenceRow(std::move(key), std::move(label), initial, 0, 1, std::move(apply));
    row.Kind = Menu::RowKind::Toggle;
    return row;
}

static bool nintendoController(GCController* controller) {
    NSString* category = controller.productCategory;
    return [category isEqualToString:@"Switch Pro Controller"] ||
        [category isEqualToString:@"Nintendo Switch Pro Controller"];
}

static Controller::PhysicalButtons physicalControllerButtons(GCExtendedGamepad* pad, bool switchPro) {
    if (!pad) return 0;
    using namespace ReMaskedController;
    PhysicalButtons buttons = 0;
    auto add = [&](bool pressed, Button button) {
        if (pressed) buttons |= PhysicalBit(button);
    };
    // Apple presents Switch Pro buttons by their printed labels.
    add(switchPro ? pad.buttonA.pressed : pad.buttonB.pressed, East);
    add(switchPro ? pad.buttonB.pressed : pad.buttonA.pressed, South);
    add(switchPro ? pad.buttonX.pressed : pad.buttonY.pressed, North);
    add(switchPro ? pad.buttonY.pressed : pad.buttonX.pressed, West);
    add(pad.leftShoulder.pressed, LeftBumper);
    add(pad.rightShoulder.pressed, RightBumper);
    add(Trigger(pad.leftTrigger.pressed, pad.leftTrigger.value, triggerDeadZone), LeftTrigger);
    add(Trigger(pad.rightTrigger.pressed, pad.rightTrigger.value, triggerDeadZone), RightTrigger);
    add(pad.buttonMenu.pressed, MenuButton);
    add(pad.buttonOptions.pressed, OptionsButton);
    add(pad.dpad.up.pressed, DpadUp);
    add(pad.dpad.down.pressed, DpadDown);
    add(pad.dpad.left.pressed, DpadLeft);
    add(pad.dpad.right.pressed, DpadRight);
    add(pad.leftThumbstickButton.pressed, LeftStickClick);
    add(pad.rightThumbstickButton.pressed, RightStickClick);
    add(pad.buttonHome.pressed, GuideButton);
    return buttons;
}

static bool settingsBindingPressed() {
    GCController* controller = gameplayController();
    const auto physical = physicalControllerButtons(controller.extendedGamepad, nintendoController(controller));
    return (Controller::Map(physical, controllerAssignments) &
            Controller::Bit(RETRO_DEVICE_ID_JOYPAD_SELECT)) != 0;
}

static std::atomic<uint16_t> gamepadButtons;
static bool settingsBackHeldOnResume;
static bool launcherConfirmHeldOnStart;
static std::array<std::atomic<int16_t>, 4> gamepadAxes{};
static std::atomic<bool> gamepadPictograph;
static std::array<std::atomic<float>, 6> motionValues{};

static std::array<float, 6> sampleMotion(GCController* controller, bool switchPro) {
    // 3DS HID coordinates: Y+ is up, so level gravity at rest is (0, -1, 0).
    constexpr std::array<float, 6> neutral{0.f, -1.f, 0.f, 0.f, 0.f, 0.f};
    if (motionSource == 0) return neutral;
    const double now = CACurrentMediaTime();
    const float dt = (lastMotionSampleTime > 0.0)
        ? std::clamp(float(now - lastMotionSampleTime), 0.001f, 0.1f)
        : (1.0f / 60.0f);
    lastMotionSampleTime = now;

    MM3D::GyroFilter::Config cfg{};
    cfg.sensitivity_x = gyroSensitivityX;
    cfg.sensitivity_y = gyroSensitivityY;
    cfg.deadzone_dps = MM3D::GyroFilter::DeadzonePercentToDps(gyroDeadzonePercent);
    cfg.invert_x = invertMotionX;
    cfg.invert_y = invertMotionY;
    cfg.auto_zero = gyroAutoZero;

    const auto sample = [&](int slot, auto gyro,
                            int orientation, double baseX) -> std::array<float, 6> {
        const auto orient = [orientation](double x, double y, double z) {
#if !TARGET_OS_TV
            switch (orientation) {
            case UIInterfaceOrientationLandscapeLeft: return std::array{y, -x, z};
            case UIInterfaceOrientationLandscapeRight: return std::array{-y, x, z};
            case UIInterfaceOrientationPortraitUpsideDown: return std::array{-x, -y, z};
            default: return std::array{x, y, z};
            }
#else
            return std::array{x, y, z};
#endif
        };
        const auto r = orient(gyro.x, gyro.y, gyro.z);
        // Built-in CoreMotion (slot 0, held upright) has yaw on r[1] and roll on r[2].
        // External GCController GCMotion (slot 1, held at a couch angle) splits horizontal yaw
        // across -r[2] and -r[1]; combine both into pure 3DS yaw (Y) with zero roll (Z=0)
        // so the virtual horizon stays level with no diagonal slant.
        const std::array<float, 3> rawDps = (slot == 1)
            ? std::array<float, 3>{
                  float(-r[0] * MM3D::GyroFilter::kRadToDeg),
                  float((-r[2] - r[1]) * 0.70710678 * baseX * MM3D::GyroFilter::kRadToDeg),
                  0.0f,
              }
            : std::array<float, 3>{
                  float(-r[0] * MM3D::GyroFilter::kRadToDeg),
                  float(r[1] * baseX * MM3D::GyroFilter::kRadToDeg),
                  float(-r[2] * baseX * MM3D::GyroFilter::kRadToDeg),
              };
        const auto conditioned = motionConditioners[slot].Process(rawDps, cfg, dt);
        const auto vg = motionConditioners[slot].VirtualGravity();
        // Libretro expects 3DS acceleration in g (Y+ up -> level down = (0, -1, 0)) and gyro in rad/s.
        return {vg[0], vg[1], vg[2],
                conditioned[0] * MM3D::GyroFilter::kDegToRad,
                conditioned[1] * MM3D::GyroFilter::kDegToRad,
                conditioned[2] * MM3D::GyroFilter::kDegToRad};
    };

    const bool wantExternal = (motionSource == 2) || (motionSource == 3);
    if (wantExternal) {
        GCMotion* sensors = controllerMotion(controller);
        if (sensors) {
            auto rotation = sensors.rotationRate;
            const auto& bias = motionCalibration[1];
            rotation.x -= bias[0]; rotation.y -= bias[1]; rotation.z -= bias[2];
            return sample(1, rotation, 0, switchPro ? -1.0 : 1.0);
        }
        if (motionSource == 2) return neutral;
    }
#if TARGET_OS_TV
    return neutral;
#else
    const auto state = motion.deviceMotion;
    if (!state) return neutral;
    auto rotation = state.rotationRate;
    const auto& bias = motionCalibration[0];
    rotation.x -= bias[0]; rotation.y -= bias[1]; rotation.z -= bias[2];
    return sample(0, rotation,
                  static_cast<UIInterfaceOrientation>(motionOrientation.load()), 1.0);
#endif
}

static bool sampleFrameInput(GCController* controller, GCExtendedGamepad* pad) {
    static __weak GCController* lastController;
    static bool switchPro;
    if (controller != lastController) {
        lastController = controller;
        switchPro = nintendoController(controller);
        motionConditioners[1].ResetAutoBias();
        if (controller) NSLog(@"REMASKED_GAMEPAD category=%@ switchPro=%d", controller.productCategory, switchPro);
    }
    auto physical = physicalControllerButtons(pad, switchPro);
    if (launcherConfirmHeldOnStart) {
        launcherConfirmHeldOnStart = pad.buttonA.pressed;
        if (launcherConfirmHeldOnStart)
            physical &= ~Controller::PhysicalBit(switchPro ? Controller::East : Controller::South);
    }
    if (settingsBackHeldOnResume) {
        settingsBackHeldOnResume = pad.buttonB.pressed;
        if (settingsBackHeldOnResume)
            physical &= ~Controller::PhysicalBit(switchPro ? Controller::South : Controller::East);
    }
    const uint16_t buttons = Controller::Map(physical, controllerAssignments);
    const uint16_t settings = Controller::Bit(RETRO_DEVICE_ID_JOYPAD_SELECT);
    const uint16_t pictograph = Controller::Bit(RETRO_DEVICE_ID_JOYPAD_R3);
    gamepadButtons.store(buttons & ~(settings | pictograph), std::memory_order_relaxed);
    const std::array sticks{pad.leftThumbstick, pad.rightThumbstick};
    for (unsigned i = 0; i < sticks.size(); ++i) {
        const auto [x, y] = Controller::Stick(sticks[i].xAxis.value, -sticks[i].yAxis.value,
                                               i == 0 ? movementDeadZone : cameraDeadZone);
        gamepadAxes[2*i].store(axis(x), std::memory_order_relaxed);
        gamepadAxes[2*i+1].store(axis(y), std::memory_order_relaxed);
    }
    gamepadPictograph.store((buttons & pictograph) != 0, std::memory_order_relaxed);
    const auto sensors = sampleMotion(controller, switchPro);
    for (unsigned i = 0; i < sensors.size(); ++i)
        motionValues[i].store(sensors[i], std::memory_order_relaxed);
    return (buttons & settings) != 0;
}

static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port) return 0;
    if (device == RETRO_DEVICE_JOYPAD) {
        const uint16_t bits = touchButtons | gamepadButtons.load(std::memory_order_relaxed);
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return int16_t(bits);
        return id < 16 && (bits & (1u << id)) != 0;
    }
    if (device == RETRO_DEVICE_ANALOG && id < 2) {
        const bool right = index == RETRO_DEVICE_INDEX_ANALOG_RIGHT;
        const int16_t touched = right ? (id ? lookY : lookX) : (id ? moveY : moveX);
        return touched ? touched : gamepadAxes[(right ? 2 : 0) + id].load(std::memory_order_relaxed);
    }
    if (device == RETRO_DEVICE_POINTER && !index && airPlayDual && bottomTouchPressed) {
        if (id == RETRO_DEVICE_ID_POINTER_PRESSED || id == RETRO_DEVICE_ID_POINTER_COUNT) return 1;
        if (id == RETRO_DEVICE_ID_POINTER_X) return bottomTouchX;
        if (id == RETRO_DEVICE_ID_POINTER_Y) return bottomTouchY;
    }
    return 0;
}

static void coreLog(retro_log_level level, const char* format, ...) {
    if (level < RETRO_LOG_WARN) return;
    char line[1536];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    NSLog(@"Azahar: %s", line);
}
static bool environment(unsigned command, void* data) {
    switch (command) {
    case RemaskedGetSettings: {
        auto& settings = *static_cast<RemaskedGameSettings*>(data);
        settings = gameSettings;
        settings.singleScreen = !airPlayDual;
        return true;
    }
    case RemaskedGetPictograph: {
        const bool held = gamepadPictograph.load(std::memory_order_relaxed);
        const bool touch = touchPictograph.exchange(false);
        *static_cast<bool*>(data) = touch || (held && !pictographStickHeld);
        pictographStickHeld = held;
        return true;
    }
    case RemaskedGetPicture:
        *static_cast<RemaskedPictureSettings*>(data) = pictureSettings;
        return true;
    case RemaskedGetTouchHud:
        *static_cast<MM3D::TouchHud::State*>(data) = landscapeArtwork && !airPlayScreen
            ? touchHud : MM3D::TouchHud::State{};
        return true;
    case RemaskedShowKeyboard: {
        const auto& req = *static_cast<const RemaskedKeyboardRequest*>(data);
        NSString* title = (req.title && req.title[0]) ? @(req.title) : @"Enter File Name";
        NSString* initial = (req.default_text && req.default_text[0]) ? @(req.default_text) : @"Link";
        const int maxLength = req.max_length > 0 ? req.max_length : 8;
        const int buttonConfig = req.button_config;
        auto submit = req.submit;
        void* context = req.context;
        auto handler = presentKeyboardPrompt;
        if (!handler) {
            const int okButton = buttonConfig > 0 ? buttonConfig : 0;
            if (submit) submit(context, initial.UTF8String, okButton);
            return true;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            handler(title, initial, maxLength, buttonConfig, submit, context);
        });
        return true;
    }
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *static_cast<const char**>(data) = dataDirectory.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto& request = *static_cast<retro_variable*>(data);
        const auto it = options.find(request.key);
        request.value = it == options.end() ? nullptr : it->second.c_str();
        return it != options.end();
    }
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *static_cast<retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool*>(data) = std::exchange(optionsChanged, false); return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *static_cast<bool*>(data) = true; return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *static_cast<unsigned*>(data) = 2; return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2: {
        const auto* definitions = static_cast<const retro_core_options_v2*>(data)->definitions;
        if (definitions) for (auto entry = definitions; entry->key; ++entry) {
            if (entry->default_value) options.try_emplace(entry->key, entry->default_value);
        }
        return true;
    }
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS: return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        static_cast<retro_log_callback*>(data)->log = coreLog; return true;
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
        *static_cast<unsigned*>(data) = RETRO_HW_CONTEXT_VULKAN; return true;
    case RETRO_ENVIRONMENT_SET_HW_RENDER:
        hardware = *static_cast<retro_hw_render_callback*>(data);
        return hardware.context_type == RETRO_HW_CONTEXT_VULKAN;
    case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE:
        negotiation = *static_cast<retro_hw_render_context_negotiation_interface_vulkan*>(data); return true;
    case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
        *static_cast<const retro_hw_render_interface_vulkan**>(data) = &video.interface;
        return video.ready();
    case RETRO_ENVIRONMENT_GET_SENSOR_INTERFACE: {
        auto& sensor = *static_cast<retro_sensor_interface*>(data);
        sensor.set_sensor_state = [](unsigned port, retro_sensor_action, unsigned) {
            return port == 0;
        };
        sensor.get_sensor_input = [](unsigned port, unsigned id) -> float {
            return port || id >= motionValues.size() ? 0 : motionValues[id].load(std::memory_order_relaxed);
        };
        return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE:
        coreMessage = static_cast<retro_message*>(data)->msg; return true;
    default: return false;
    }
}

static bool captureFrameTiming() {
    static const bool enabled = getenv("REMASKED_CONTROLLER_TIMING") != nullptr;
    return enabled;
}
static std::atomic<uint64_t> capturedAudioFrames{0};

static size_t audio(const int16_t* samples, size_t count) {
    if (!audioPlayer || !audioFormat || !count) return count;
    if (count > 8192) return count;
    auto buffer = [[AVAudioPCMBuffer alloc] initWithPCMFormat:audioFormat frameCapacity:AVAudioFrameCount(count)];
    buffer.frameLength = AVAudioFrameCount(count);
    auto channels = buffer.floatChannelData;
    for (size_t i = 0; i < count; ++i) {
        channels[0][i] = samples[2*i] / 32768.f;
        channels[1][i] = samples[2*i+1] / 32768.f;
    }
    [audioPlayer scheduleBuffer:buffer completionHandler:nil];
    if (captureFrameTiming()) capturedAudioFrames.fetch_add(count, std::memory_order_relaxed);
    return count;
}

static void setRetroTouchButton(unsigned button, bool pressed) {
    const auto bit = uint16_t(1u << button);
    if (pressed) touchButtons.fetch_or(bit);
    else touchButtons.fetch_and(uint16_t(~bit));
}

void ReMaskedIOSTouchButton(int button, bool pressed) {
#if !TARGET_OS_TV
    if (pressed && touchVibration) {
        UIImpactFeedbackGenerator* feedback = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
        [feedback impactOccurred];
    }
#endif
    if (button == ReMaskedTouchPictograph) {
        if (pressed) touchPictograph = true;
        return;
    }
    constexpr int mapping[] = {
        RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B,
        RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y,
        -1, -1, RETRO_DEVICE_ID_JOYPAD_START, -1, -1,
        RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2,
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
        RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT
    };
    if (button == 4 || button == 7) {
        if (pressed && touchSettings) dispatch_async(dispatch_get_main_queue(), touchSettings);
        return;
    }
    if (button >= 0 && button < int(std::size(mapping)) && mapping[button] >= 0)
        setRetroTouchButton(unsigned(mapping[button]), pressed);
}

void ReMaskedIOSTouchAxis(int axis, int16_t value) {
    switch (axis) {
    case 0: moveX = value; break;
    case 1: moveY = value; break;
    case 2: lookX = value; break;
    case 3: lookY = value; break;
    case 4: setRetroTouchButton(RETRO_DEVICE_ID_JOYPAD_L, value > 0); break;
    case 5: setRetroTouchButton(RETRO_DEVICE_ID_JOYPAD_R, value > 0); break;
    }
}

void ReMaskedAzaharReleaseTouch() {
    touchButtons = 0;
    moveX = 0; moveY = 0; lookX = 0; lookY = 0;
    touchPictograph = false;
}

CGRect ReMaskedAzaharTouchCanvas(CGRect safe) {
    if (airPlayScreen) return safe;
    const CGRect controls = CGRectIntersection(safe, touchPicture);
    return CGRectIsEmpty(controls) ? RetroVideo::fit(safe, 400, 240) : controls;
}

CGRect ReMaskedAzaharBottomPicture() { return bottomPicture; }

@interface ReMaskedBottomTouchView : UIView
@property(nonatomic,weak) UITouch* activeTouch;
- (void)cancelTouch;
@end

@implementation ReMaskedBottomTouchView
- (void)updateTouch:(UITouch*)touch {
    if (!airPlayDual || CGRectIsEmpty(self.bounds)) return;
    const auto point = [touch locationInView:self];
    const CGFloat x = std::clamp(point.x / CGRectGetWidth(self.bounds), .5 / 320, 319.5 / 320);
    const CGFloat y = std::clamp(point.y / CGRectGetHeight(self.bounds), .5 / 240, 239.5 / 240);
    // Libretro's pointer is normalized over the full 400×480 framebuffer.
    bottomTouchX = axis(.8 * (2*x - 1));
    bottomTouchY = axis(y);
    bottomTouchPressed = true;
}
- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    if (self.activeTouch) return;
    self.activeTouch = touches.anyObject;
    [self updateTouch:self.activeTouch];
}
- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    if (self.activeTouch && [touches containsObject:self.activeTouch]) [self updateTouch:self.activeTouch];
}
- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    if (self.activeTouch && [touches containsObject:self.activeTouch]) [self cancelTouch];
}
- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    [self touchesEnded:touches withEvent:event];
}
- (void)cancelTouch {
    self.activeTouch = nil;
    bottomTouchPressed = false;
}
@end

void ReMaskedAzaharPublishTouchHud(const CGRect* controls) {
    touchHud = {};
    if (!controls || CGRectIsEmpty(touchPicture)) return;
    touchHud.enabled = true;
    for (unsigned i = 0; i < touchHud.anchors.size(); ++i) {
        const CGRect control = controls[i];
        if (CGRectIsEmpty(control)) continue;
        touchHud.anchors[i] = MM3D::TouchHud::Project(
            (CGRectGetMidX(control) - CGRectGetMinX(touchPicture)) / touchPicture.size.width,
            (CGRectGetMidY(control) - CGRectGetMinY(touchPicture)) / touchPicture.size.height,
            std::min(control.size.width, control.size.height) / touchPicture.size.width,
            touchPicture.size.width, touchPicture.size.height, 0, 0,
            touchPicture.size.width, touchPicture.size.height, false);
        auto& anchor = touchHud.anchors[i];
        const float expand = video.topPictureAspect() / RemaskedNativeAspect;
        anchor.x = 200.f + (anchor.x - 200.f) * expand;
    }
}

#if TARGET_OS_TV
@interface ReMaskedPrototype : GCEventViewController <MTKViewDelegate> {
#else
@interface ReMaskedPrototype : UIViewController <MTKViewDelegate, UIDocumentPickerDelegate> {
#endif
    std::unique_ptr<Menu::Model> _launcherModel;
    double _launcherInputTime;
}
@property(nonatomic,strong) NSURL* root;
@property(nonatomic,strong) NSURL* documents;
@property(nonatomic) BOOL importingROM;
@property(nonatomic,strong) MTKView* screen;
@property(nonatomic,strong) UIView* airPlayBackdrop;
@property(nonatomic,strong) ReMaskedBottomTouchView* bottomTouchView;
@property(nonatomic,strong) UIView* launcher;
@property(nonatomic,strong) UIImageView* launcherMasks;
@property(nonatomic,strong) UILabel* launcherTitle;
@property(nonatomic,strong) UIStackView* launcherButtons;
@property(nonatomic,strong) CADisplayLink* launcherInputLink;
@property(nonatomic) BOOL settingsButtonHeld;
@property(nonatomic,strong) UILabel* status;
@property(nonatomic,strong) UIButton* start;
@property(nonatomic,copy) NSString* pickerPurpose;
@property(nonatomic) BOOL live;
@property(nonatomic) BOOL syncingDrive;
@property(nonatomic) BOOL foregroundSaveCheckPending;
@property(nonatomic) BOOL cloudSaveReloadAvailable;
#if TARGET_OS_TV
@property(nonatomic) BOOL thirtyFPS;
#endif
#if TARGET_OS_TV && defined(REMASKED_TV_CLOUD_CONTAINER)
@property(nonatomic,copy) NSString* tvCloudLastStatus;
#endif
@property(nonatomic) double last;
@property(nonatomic) NSUInteger frames;
@property(nonatomic) NSUInteger hitches;
@property(nonatomic) double worst;
- (void)startGame;
- (void)importROM:(NSURL*)inputURL;
- (void)openSettings;
- (void)importSaves;
- (void)exportSaves;
- (void)prepareDriveSaves;
- (void)refreshSavesAfterForeground;
- (void)offerCloudSaveReload;
- (void)backUpDriveSaves;
#if TARGET_OS_TV
- (BOOL)restoreLocalSaves;
- (void)backUpLocalSaves;
#endif
#if TARGET_OS_TV && defined(REMASKED_TV_CLOUD_CONTAINER)
- (void)updateTVCloud;
#endif
- (void)updateAirPlay;
- (void)updateAirPlayIdleTimer;
#if !TARGET_OS_TV
- (void)syncDrive:(ReMaskedDrive::Content)content
       resolution:(ReMaskedDrive::Resolution)resolution showResult:(BOOL)showResult;
#endif
- (Menu::Document)settingsDocument;
@end

static UIColor* LauncherSelectionColor() {
    return [UIColor colorWithRed:185/255.0 green:125/255.0 blue:242/255.0 alpha:1];
}

@interface ReMaskedLauncherButton : UIButton
@property(nonatomic,strong) CAGradientLayer* selectionBanner;
@end

@implementation ReMaskedLauncherButton
#if TARGET_OS_TV
- (BOOL)canBecomeFocused {
    return gameplayController() == nil && [super canBecomeFocused];
}
#endif
- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.selectionBanner = [CAGradientLayer layer];
    self.selectionBanner.colors = @[(id)UIColor.clearColor.CGColor,
        (id)[LauncherSelectionColor() colorWithAlphaComponent:.20].CGColor];
    self.selectionBanner.startPoint = CGPointMake(0,.5);
    self.selectionBanner.endPoint = CGPointMake(1,.5);
    self.selectionBanner.cornerRadius = 4;
    self.selectionBanner.hidden = YES;
    [self.layer insertSublayer:self.selectionBanner atIndex:0];
    [self setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
    [self setTitleColor:LauncherSelectionColor() forState:UIControlStateSelected];
    [self setTitleColor:LauncherSelectionColor() forState:UIControlStateHighlighted];
    [self setTitleColor:LauncherSelectionColor() forState:UIControlStateSelected | UIControlStateHighlighted];
    [self setTitleColor:UIColor.lightGrayColor forState:UIControlStateDisabled];
    return self;
}
- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    self.selectionBanner.hidden = !(self.selected || self.highlighted);
}
- (void)setHighlighted:(BOOL)highlighted {
    [super setHighlighted:highlighted];
    self.selectionBanner.hidden = !(self.selected || self.highlighted);
}
- (void)layoutSubviews {
    [super layoutSubviews];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.selectionBanner.frame = self.bounds;
    [CATransaction commit];
}
@end

static __weak ReMaskedPrototype* airPlayHost;

@implementation ReMaskedPrototype
- (UIButton*)button:(NSString*)label action:(SEL)action {
    UIButton* button = [[ReMaskedLauncherButton alloc] initWithFrame:CGRectZero];
    const CGFloat font = TARGET_OS_TV ? 34 : 17;
    button.titleLabel.font = [UIFont fontWithName:@"FiraSans-Bold" size:font] ?: [UIFont boldSystemFontOfSize:font];
    button.contentEdgeInsets = UIEdgeInsetsMake(0,12,0,12);
    button.contentHorizontalAlignment = UIControlContentHorizontalAlignmentRight;
    [button.heightAnchor constraintGreaterThanOrEqualToConstant:44].active = YES;
    [button setTitle:label forState:UIControlStateNormal];
    [button addTarget:self action:action forControlEvents:LauncherActivation];
    return button;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
#if TARGET_OS_TV
    self.controllerUserInteractionEnabled = YES;
    self.documents = [[NSFileManager.defaultManager URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject
        URLByAppendingPathComponent:@"Majora ReMasked" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:self.documents withIntermediateDirectories:YES attributes:nil error:nil];
#else
    self.documents = [[NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask] firstObject];
#endif
    [self selectCartridgeRegion:Preference("EuropeanCartridge", 0)];
    self.screen = [[MTKView alloc] initWithFrame:self.view.bounds device:MTLCreateSystemDefaultDevice()];
    self.screen.framebufferOnly = YES;
    self.screen.clearColor = MTLClearColorMake(0,0,0,1);
    self.screen.preferredFramesPerSecond = 60;
    self.screen.delegate = self;
    self.screen.paused = YES;
    [self.view addSubview:self.screen];
    self.airPlayBackdrop = [UIView new];
    self.airPlayBackdrop.backgroundColor = UIColor.blackColor;
    self.airPlayBackdrop.userInteractionEnabled = NO;
    self.airPlayBackdrop.hidden = YES;
    [self.view addSubview:self.airPlayBackdrop];
    self.bottomTouchView = [ReMaskedBottomTouchView new];
    self.bottomTouchView.hidden = YES;
    [self.view addSubview:self.bottomTouchView];
    __weak ReMaskedPrototype* host = self;
    touchSettings = ^{ [host openSettings]; };
    presentKeyboardPrompt = ^(NSString* title, NSString* initial, int maxLength, int buttonConfig,
                              void (*submit)(void* context, const char* text, int button),
                              void* context) {
        ReMaskedPrototype* strongHost = host;
        const int okButton = buttonConfig > 0 ? buttonConfig : 0;
        if (!strongHost || strongHost.presentedViewController) {
            if (submit) submit(context, initial.UTF8String, okButton);
            return;
        }
        strongHost.screen.paused = YES;
#if TARGET_OS_TV
        strongHost.controllerUserInteractionEnabled = YES;
#endif
        gamepadButtons.store(0, std::memory_order_relaxed);
        touchButtons.store(0, std::memory_order_relaxed);
        auto resume = ^{
            launcherConfirmHeldOnStart = gameplayController().extendedGamepad.buttonA.pressed;
            settingsBackHeldOnResume = gameplayController().extendedGamepad.buttonB.pressed;
#if TARGET_OS_TV
            strongHost.controllerUserInteractionEnabled = gameplayController() == nil;
#endif
            strongHost.screen.paused = NO;
        };
        UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
            message:[NSString stringWithFormat:@"Enter a name (up to %d characters).", maxLength]
            preferredStyle:UIAlertControllerStyleAlert];
        [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
            field.text = initial;
            field.placeholder = @"Link";
            field.autocorrectionType = UITextAutocorrectionTypeNo;
            field.returnKeyType = UIReturnKeyDone;
            field.clearButtonMode = UITextFieldViewModeWhileEditing;
        }];
        if (buttonConfig >= 1) {
            [alert addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel
                handler:^(UIAlertAction*) {
                    if (submit) submit(context, "", 0);
                    resume();
                }]];
        }
        [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault
            handler:^(UIAlertAction*) {
                NSString* entered = alert.textFields.firstObject.text ?: @"";
                NSString* trimmed = [entered stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
                if (trimmed.length == 0) trimmed = @"Link";
                if (trimmed.length > (NSUInteger)maxLength) {
                    NSRange range = [trimmed rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, (NSUInteger)maxLength)];
                    trimmed = [trimmed substringWithRange:range];
                    while (trimmed.length > (NSUInteger)maxLength && trimmed.length > 0) {
                        trimmed = [trimmed substringToIndex:trimmed.length - 1];
                    }
                }
                if (submit) submit(context, trimmed.UTF8String, okButton);
                resume();
            }]];
        [strongHost presentViewController:alert animated:YES completion:nil];
    };
    self.launcher = [UIView new];
    self.launcher.backgroundColor = [UIColor colorWithRed:8/255.0 green:7/255.0 blue:13/255.0 alpha:1];
    [self.view addSubview:self.launcher];

    self.launcherMasks = [[UIImageView alloc] initWithImage:[UIImage imageNamed:@"ReMaskedMasks.png"]];
    self.launcherMasks.contentMode = UIViewContentModeScaleAspectFit;
    [self.launcher addSubview:self.launcherMasks];

    self.launcherTitle = [UILabel new];
    self.launcherTitle.text = @"Majora ReMasked";
    self.launcherTitle.font = [UIFont fontWithName:@"FiraSans-Bold" size:34] ?: [UIFont boldSystemFontOfSize:34];
    self.launcherTitle.textColor = UIColor.whiteColor;
    self.launcherTitle.adjustsFontSizeToFitWidth = YES;
    self.launcherTitle.minimumScaleFactor = .65;
    [self.launcher addSubview:self.launcherTitle];

    self.status = [UILabel new];
    self.status.font = [UIFont systemFontOfSize:TARGET_OS_TV ? 26 : 13];
    self.status.textColor = UIColor.lightGrayColor;
    self.status.numberOfLines = 2;
    [self.launcher addSubview:self.status];
    self.start = [self button:@"Start game" action:@selector(startGame)];
    UIButton* settings = [self button:@"Settings" action:@selector(openSettings)];
    self.launcherButtons = [[UIStackView alloc] initWithArrangedSubviews:@[self.start,settings]];
    self.launcherButtons.axis = UILayoutConstraintAxisVertical;
    self.launcherButtons.distribution = UIStackViewDistributionFillEqually;
    self.launcherButtons.spacing = 6;
    [self.launcher addSubview:self.launcherButtons];

    Menu::Tab actions;
    for (UIButton* button in self.launcherButtons.arrangedSubviews) {
        __weak UIButton* action = button;
        Menu::Row row;
        row.Kind = Menu::RowKind::Action;
        row.Activate = [action] {
            if (action.enabled) [action sendActionsForControlEvents:LauncherActivation];
            return Menu::WriteResult{};
        };
        actions.Rows.push_back(std::move(row));
    }
    Menu::Document launcherMenu;
    launcherMenu.Tabs.push_back(std::move(actions));
    _launcherModel = std::make_unique<Menu::Model>(std::move(launcherMenu));
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (!self.launcher.hidden) [self startLauncherInput];
}

- (void)viewDidDisappear:(BOOL)animated {
    [super viewDidDisappear:animated];
    [self stopLauncherInput];
}

- (void)startLauncherInput {
    if (self.launcherInputLink) return;
    _launcherModel->Open();
    _launcherInputTime = 0;
    self.launcherInputLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(updateLauncherInput:)];
    [self.launcherInputLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

- (void)stopLauncherInput {
    [self.launcherInputLink invalidate];
    self.launcherInputLink = nil;
}

- (void)updateLauncherInput:(CADisplayLink*)sender {
    const double elapsed = _launcherInputTime ? std::min(sender.timestamp - _launcherInputTime, .1) : 0;
    _launcherInputTime = sender.timestamp;
    if (self.launcher.hidden || UIApplication.sharedApplication.applicationState != UIApplicationStateActive)
        return;
    const auto connected = menuControllerInput();
    const auto held = connected.value_or(Menu::Input{});
    if (self.presentedViewController) return;
    _launcherModel->Update({.Up = held.Up, .Down = held.Down, .Confirm = held.Confirm}, elapsed);
    const auto focused = _launcherModel->RowIndex();
    NSUInteger index = 0;
    for (UIButton* button in self.launcherButtons.arrangedSubviews) {
        const bool selected = connected && index == focused;
        ++index;
        if (selected != button.selected) button.selected = selected;
    }
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
#if !TARGET_OS_TV
    motionOrientation.store(self.view.window.windowScene.interfaceOrientation);
#endif
    self.launcher.frame = self.view.bounds;
    CGRect safe = UIEdgeInsetsInsetRect(self.view.bounds,self.view.safeAreaInsets);
    const CGFloat x = CGRectGetMinX(safe), y = CGRectGetMinY(safe);
    const CGFloat w = CGRectGetWidth(safe), h = CGRectGetHeight(safe);
    self.airPlayBackdrop.frame = self.view.bounds;
    const bool upright = h > w;
    self.launcherTitle.textAlignment = NSTextAlignmentRight;
    self.status.textAlignment = upright ? NSTextAlignmentLeft : NSTextAlignmentRight;
    for (UIButton* button in self.launcherButtons.arrangedSubviews)
        button.contentHorizontalAlignment = UIControlContentHorizontalAlignmentRight;

    if (upright) {
        self.launcherTitle.font = [UIFont boldSystemFontOfSize:24];
        self.launcherTitle.frame = CGRectMake(x+w*.31,y+12,w*.64,50);
        self.launcherMasks.frame = CGRectMake(x+w*.02,y+h*.16,w*.56,h*.78);
        self.launcherButtons.spacing = 18;
        self.launcherButtons.frame = CGRectMake(x+w*.36,y+std::max(110.0,h-144),w*.59,114);
        self.status.textColor = self.launcherTitle.textColor;
        self.status.frame = CGRectMake(x+16,y+h-42,w-32,40);
    } else {
        const CGFloat titleFont = TARGET_OS_TV ? 60 : 34;
        self.launcherTitle.font = [UIFont fontWithName:@"FiraSans-Bold" size:titleFont] ?:
            [UIFont boldSystemFontOfSize:titleFont];
        const CGFloat titleX = x+w*.34, titleWidth = w*.61;
        const CGFloat bottom = TARGET_OS_TV ? 110 : 54;
        const CGFloat buttonHeight = TARGET_OS_TV ? 168 : 94;
        const CGFloat buttonY = y+h-bottom-buttonHeight;
        self.launcherTitle.frame = CGRectMake(titleX,y+10,titleWidth,TARGET_OS_TV ? 86 : 48);
        self.launcherMasks.frame = CGRectMake(x+w*.02,y+h*.08,w*.53,h*.84);
        self.launcherButtons.spacing = TARGET_OS_TV ? 14 : 6;
        self.launcherButtons.frame = CGRectMake(titleX,buttonY,titleWidth,buttonHeight);
        self.status.textColor = UIColor.lightGrayColor;
        self.status.frame = CGRectMake(titleX,buttonY+buttonHeight+5,titleWidth,TARGET_OS_TV ? 82 : 42);
    }
#if TARGET_OS_TV
    // The game fills the TV surface. Menus and HUD use safe-area insets separately.
    self.screen.frame = self.view.bounds;
#else
    auto rect = [](CGRect r) { return ReMaskedDuo::Rect{float(r.origin.x),float(r.origin.y),
        float(r.size.width),float(r.size.height)}; };
    ReMaskedIOS::PhonePortrait.Publish(rect(self.view.bounds),rect(safe),
        (!airPlayScreen || airPlayDual) && UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPhone,
        airPlayDual ? 4.f / 3.f : 16.f / 9.f);
    auto portrait = ReMaskedIOS::PhonePortrait.Pixels(self.view.bounds.size.width,self.view.bounds.size.height);
    const bool fullLandscape = self.view.bounds.size.width > self.view.bounds.size.height &&
        Preference("PictureAspect", DefaultPictureAspect) == 3 && !Preference("SoftwareRenderer", 0);
    const CGFloat rail = airPlayDual ? std::min<CGFloat>(132, w*.24) : 0;
    self.screen.frame = portrait.Active() ? CGRectMake(portrait.Game.X,portrait.Game.Y,
        portrait.Game.Width,portrait.Game.Height) : airPlayScreen ? CGRectInset(safe,rail,0)
        : fullLandscape ? self.view.bounds : safe;
#endif
    self.bottomTouchView.frame = RetroVideo::fit(self.screen.frame, 320, 240);
    [self updateTouchPicture];
}

- (void)updateTouchPicture {
    const int aspectMode = std::clamp(Preference("PictureAspect", DefaultPictureAspect), 0, 3);
    const CGSize size = (airPlayScreen ?: self.screen).bounds.size;
    const float freeAspect = size.height > 0 ? size.width / size.height : RemaskedNativeAspect;
    const float wanted = aspectMode < int(PictureAspects.size()) ? PictureAspects[aspectMode] : freeAspect;
    video.setPictureAspect(Preference("SoftwareRenderer", 0) ? RemaskedNativeAspect
                           : std::clamp(wanted, RemaskedNativeAspect, 3.f));
    const CGRect frame = [self.screen convertRect:self.screen.bounds toView:self.view.window];
    const CGRect next = video.picture(frame);
    const CGRect safe = [self.view convertRect:self.view.safeAreaLayoutGuide.layoutFrame toView:self.view.window];
    pictureSettings = {video.topPictureAspect()};
    if (!airPlayScreen && next.size.height > 0) {
        const CGFloat units = 240. / next.size.height;
        pictureSettings.leftInset = std::max(0., CGRectGetMinX(safe) - CGRectGetMinX(next)) * units;
        pictureSettings.rightInset = std::max(0., CGRectGetMaxX(next) - CGRectGetMaxX(safe)) * units;
    }
    const CGRect bottom = airPlayDual ? [self.view convertRect:self.bottomTouchView.frame
                                                         toView:self.view.window] : CGRectNull;
    const bool sameBottom = (CGRectIsNull(bottom) && CGRectIsNull(bottomPicture)) ||
                            CGRectEqualToRect(bottom, bottomPicture);
    if (CGRectEqualToRect(touchPicture, next) && sameBottom) return;
    touchPicture = next;
    bottomPicture = bottom;
    // The overlay is attached to the UIWindow rather than the game view.
#if !TARGET_OS_TV
    ReMaskedIOS_RefreshTouchLayout();
#endif
}

#if !TARGET_OS_TV
static constexpr std::array<const char*, 13> TouchControlNames{
    "Action", "Sword", "Item X", "Item Y", "Item I", "Item II", "Target", "Shield",
    "Start / Items menu", "Select / App settings", "D-pad", "Movement stick", "Camera stick"
};
#endif

- (void)showTouch {
#if !TARGET_OS_TV
    ReMaskedIOS_SetTouchControlsMenuVisible(0);
    ReMaskedIOS_SetTouchControlsEnabled(touchControlsEnabled);
    ReMaskedIOS_SetFaceButtonLayout(std::clamp(Preference("FaceLayout", 0), 0, 2));
    ReMaskedIOS_SetTouchLeftStickFloating(!Preference("FixedStick", 0));
    ReMaskedIOS_SetTouchOpacity(Preference("TouchOpacity", 28) / 100.f);
    ReMaskedIOS_SetTouchScale(Preference("TouchScale", 100) / 100.f);
    ReMaskedIOS_SetTouchOptions(Preference("ShoulderLabels", 0), Preference("DragLook", 0));
    ReMaskedIOS_SetExtraShoulders(Preference("ExtraShoulders", 1));
    unsigned hidden = 0;
    for (unsigned i = 0; i < TouchControlNames.size(); ++i) {
        const auto key = std::string("Touch.") + std::to_string(i);
        if (!Preference((key + ".Visible").c_str(), 1)) hidden |= 1u << i;
        ReMaskedIOS_SetControlSize(i, Preference((key + ".Size").c_str(), 100) / 100.f);
    }
    ReMaskedAzaharSetTouchVisibility(hidden, Preference("HideWithController", 0));
#endif
}
- (void)updateAirPlay {
    airPlayDual = airPlayScreen && Preference("AirPlayMode", 0) == int(AirPlayMode::TopScreen);
    airPlayScreen.delegate = self;
    const char* layout = airPlayDual ? "default" : "single_screen";
    if (self.live && options["citra_layout_option"] != layout) {
        options["citra_layout_option"] = layout;
        options["citra_enable_touch_touchscreen"] = airPlayDual ? "enabled" : "disabled";
        optionsChanged = true;
    }
    ReMaskedAzaharReleaseTouch();
    ReMaskedAzaharPublishTouchHud(nullptr);
    self.airPlayBackdrop.hidden = !airPlayScreen || airPlayDual;
    [self.bottomTouchView cancelTouch];
    self.bottomTouchView.hidden = !airPlayDual || self.screen.paused;
    [self.view setNeedsLayout];
    if (self.live && !self.screen.paused) [self showTouch];
#if !TARGET_OS_TV
    ReMaskedIOS_RefreshTouchLayout();
#endif
    [self updateAirPlayIdleTimer];
    NSLog(@"REMASKED_AIRPLAY mode=%@",
          !airPlayScreen ? @"local" : airPlayDual ? @"top-screen" : @"single-screen");
}
- (void)updateAirPlayIdleTimer {
    UIApplication.sharedApplication.idleTimerDisabled = airPlayScreen && self.live && !self.screen.paused
        && self.view.window.windowScene.activationState == UISceneActivationStateForegroundActive;
}
- (void)editTouchLayout {
#if !TARGET_OS_TV
    if (!self.live || airPlayDual) return;
    [self showTouch];
    ReMaskedIOS_SetTouchControlsMenuVisible(1);
    ReMaskedIOS_EditTouchLayout();
#endif
}
- (void)selectCartridgeRegion:(BOOL)european {
    EuropeanPreview = european;
    self.root = european ? [self.documents URLByAppendingPathComponent:@"European Rev 1" isDirectory:YES]
                         : self.documents;
    dataDirectory = self.root.fileSystemRepresentation;
    SavePreference("EuropeanCartridge", european);
    LoadGamePreferences();
#if TARGET_OS_TV && defined(REMASKED_TV_CLOUD_CONTAINER)
    ReMaskedTVCloudConfigure(self.saveDirectory.fileSystemRepresentation, european);
#endif
}

- (NSURL*)rom {
    NSURL* installed = [self.root URLByAppendingPathComponent:@"Majora.cci"];
#if TARGET_OS_TV
    if (!EuropeanPreview && ![NSFileManager.defaultManager fileExistsAtPath:installed.path]) {
        NSURL* testCartridge = [TVTestContent() URLByAppendingPathComponent:@"Majora.cci"];
        if ([NSFileManager.defaultManager fileExistsAtPath:testCartridge.path]) return testCartridge;
    }
#endif
    return installed;
}
- (void)chooseROM {
    if (self.live || self.importingROM || self.syncingDrive) return;
#if TARGET_OS_TV
    NSURL* incoming = [self.documents URLByAppendingPathComponent:@"Import.cci"];
    if ([NSFileManager.defaultManager fileExistsAtPath:incoming.path]) {
        [self importROM:incoming];
    } else {
        [self settingsNotice:@"Transfer your decrypted cartridge from your Mac as Import.cci, then select Choose ROM again."];
    }
#else
    self.pickerPurpose = @"rom";
    auto picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeData] asCopy:NO];
    picker.delegate = self;
    [(self.presentedViewController ?: self) presentViewController:picker animated:YES completion:nil];
#endif
}
- (NSURL*)modelActor {
    return [self.root URLByAppendingPathComponent:
        @"Azahar/load/mods/0004000000125500/romfs/actors/zelda2_link_child_new.gar.lzs"];
}

- (NSURL*)importedActor {
    return [[self.root URLByAppendingPathComponent:@"Models" isDirectory:YES]
        URLByAppendingPathComponent:@"zelda2_link_child_new.gar.lzs"];
}

- (void)choosePreparedModel {
    if (self.live) return;
#if TARGET_OS_TV
    NSURL* prepared = [self.documents URLByAppendingPathComponent:@"zelda2_link_child_new.gar.lzs"];
    if ([NSFileManager.defaultManager fileExistsAtPath:prepared.path]) [self installPreparedModel:prepared];
    else [self settingsNotice:@"Transfer the prepared Link actor from your Mac, then select this option."];
#else
    self.pickerPurpose = @"model";
    UIDocumentPickerViewController* picker =
        [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeFolder, UTTypeData] asCopy:NO];
    picker.delegate = self;
    [(self.presentedViewController ?: self) presentViewController:picker animated:YES completion:nil];
#endif
}

- (void)installPreparedModel:(NSURL*)selection {
    if (self.live) return;
    const BOOL access = [selection startAccessingSecurityScopedResource];
    __block NSData* actor;
    NSFileCoordinator* coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
    [coordinator coordinateReadingItemAtURL:selection options:0 error:nil byAccessor:^(NSURL* url) {
        NSNumber* directory;
        [url getResourceValue:&directory forKey:NSURLIsDirectoryKey error:nil];
        if (directory.boolValue)
            url = [url URLByAppendingPathComponent:@"romfs/actors/zelda2_link_child_new.gar.lzs"];
        if (![url.lastPathComponent isEqualToString:@"zelda2_link_child_new.gar.lzs"]) return;
        NSNumber* size;
        if ([url getResourceValue:&size forKey:NSURLFileSizeKey error:nil] &&
            size.unsignedLongLongValue >= 16 && size.unsignedLongLongValue <= 32 * 1024 * 1024)
            actor = [NSData dataWithContentsOfURL:url];
    }];
    if (access) [selection stopAccessingSecurityScopedResource];
    if (actor.length < 16 || std::memcmp(actor.bytes, "LzS", 3)) {
        [self settingsNotice:@"Choose a prepared MM3D model folder with its compressed Link actor, or the prepared actor file."];
        return;
    }
    NSFileManager* files = NSFileManager.defaultManager;
    NSURL* target = self.modelActor;
    NSData* existing = [NSData dataWithContentsOfURL:target];
    NSData* recorded = [NSData dataWithContentsOfURL:self.importedActor];
    if ([files fileExistsAtPath:target.path] && (!recorded || ![existing isEqualToData:recorded])) {
        [self settingsNotice:@"The game already has a model override installed outside this menu."];
        return;
    }
    NSError* error;
    if (![files createDirectoryAtURL:target.URLByDeletingLastPathComponent
          withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![files createDirectoryAtURL:self.importedActor.URLByDeletingLastPathComponent
          withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![actor writeToURL:target options:NSDataWritingAtomic error:&error]) {
        [self settingsNotice:error.localizedDescription];
        return;
    }
    if (![actor writeToURL:self.importedActor options:NSDataWritingAtomic error:&error]) {
        if (existing) [existing writeToURL:target options:NSDataWritingAtomic error:nil];
        else [files removeItemAtURL:target error:nil];
        [self settingsNotice:error.localizedDescription];
        return;
    }
    [self settingsNotice:@"The prepared actor will load the next time you start the game."];
}

- (void)restoreOriginalModel {
    if (self.live) return;
    NSURL* target = self.modelActor;
    NSFileManager* files = NSFileManager.defaultManager;
    if (![files fileExistsAtPath:target.path]) {
        [self settingsNotice:@"The original model is already selected."];
        return;
    }
    NSData* imported = [NSData dataWithContentsOfURL:self.importedActor];
    if (!imported || ![imported isEqualToData:[NSData dataWithContentsOfURL:target]]) {
        [self settingsNotice:@"This override was installed outside the ReMasked settings menu."];
        return;
    }
    NSError* error;
    [self settingsNotice:[files removeItemAtURL:target error:&error] ?
        @"Original Link will load the next time you start the game." : error.localizedDescription];
}

- (NSURL*)saveDirectory {
    NSString* path = ReMaskedDrive::AzaharSavesPath();
    if (EuropeanPreview) path = [path stringByReplacingOccurrencesOfString:@"/00125500/" withString:@"/00125600/"];
    return [self.root URLByAppendingPathComponent:path isDirectory:YES];
}

#if !TARGET_OS_TV
- (void)syncDrive:(ReMaskedDrive::Content)content
       resolution:(ReMaskedDrive::Resolution)resolution showResult:(BOOL)showResult {
    using namespace ReMaskedDrive;
    if (self.syncingDrive || (self.live && content != Content::AzaharBackup)) return;
    if (!Preference("ICloudDriveEnabled", 1)) return;
    self.syncingDrive = YES;
    if (!self.live) {
        self.start.enabled = NO;
        self.status.text = @"Syncing iCloud Drive…";
    }
    auto panel = self.presentedViewController;
    if ([panel isKindOfClass:ReMaskedSettingsPanel.class])
        [(ReMaskedSettingsPanel*)panel refreshSettings];
    ReMaskedDrive::Sync(self.root, nil, resolution, ^(Result result) {
        self.syncingDrive = NO;
        self.start.enabled = YES;
        if (result.ok && content == Content::AzaharData) SavePreference("ICloudDriveInitialized", 1);
        if (!self.live) self.status.text = result.message;
        UIViewController* settings = self.presentedViewController;
        if ([settings isKindOfClass:ReMaskedSettingsPanel.class])
            [(ReMaskedSettingsPanel*)settings refreshSettings];
        if (!result.conflict) {
            if (showResult && UIApplication.sharedApplication.applicationState == UIApplicationStateActive)
                [self settingsNotice:result.message];
            if (self.foregroundSaveCheckPending)
                [self refreshSavesAfterForeground];
            return;
        }
        self.foregroundSaveCheckPending = NO;
        if (self.view.window.windowScene.activationState != UISceneActivationStateForegroundActive) {
            self.foregroundSaveCheckPending = YES;
            return;
        }
        UIAlertController* conflict = [UIAlertController alertControllerWithTitle:@"Drive sync conflict"
            message:result.message preferredStyle:UIAlertControllerStyleAlert];
        [conflict addAction:[UIAlertAction actionWithTitle:@"Keep local copies" style:UIAlertActionStyleDefault
            handler:^(UIAlertAction*) { [self syncDrive:content resolution:Resolution::Local showResult:YES]; }]];
        [conflict addAction:[UIAlertAction actionWithTitle:@"Keep Drive copies" style:UIAlertActionStyleDefault
            handler:^(UIAlertAction*) { [self syncDrive:content resolution:Resolution::Drive showResult:YES]; }]];
        [conflict addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
        [(self.presentedViewController ?: self) presentViewController:conflict animated:YES completion:nil];
    }, content);
}

- (void)prepareDriveSaves {
    const auto content = Preference("ICloudDriveInitialized", 0)
        ? ReMaskedDrive::Content::AzaharSaves : ReMaskedDrive::Content::AzaharData;
    [self syncDrive:content resolution:ReMaskedDrive::Resolution::Ask showResult:NO];
}

- (void)refreshSavesAfterForeground {
    using namespace ReMaskedDrive;
    if (!Preference("ICloudDriveEnabled", 1)) {
        self.foregroundSaveCheckPending = NO;
        return;
    }
    self.foregroundSaveCheckPending = YES;
    if (self.syncingDrive ||
        self.view.window.windowScene.activationState != UISceneActivationStateForegroundActive)
        return;
    self.foregroundSaveCheckPending = NO;
    if (!self.live) {
        [self syncDrive:Content::AzaharSaves resolution:Resolution::Ask showResult:NO];
        return;
    }
    self.syncingDrive = YES;
    ReMaskedDrive::Sync(self.root, nil, Resolution::Ask, ^(Result result) {
        self.syncingDrive = NO;
        self.cloudSaveReloadAvailable = result.ok && result.pendingImport;
        if (self.foregroundSaveCheckPending) [self refreshSavesAfterForeground];
        else [self offerCloudSaveReload];
    }, Content::AzaharCheck);
}

- (void)offerCloudSaveReload {
    if (!self.cloudSaveReloadAvailable || self.presentedViewController || self.syncingDrive ||
        self.view.window.windowScene.activationState != UISceneActivationStateForegroundActive)
        return;
    self.cloudSaveReloadAvailable = NO;
    const BOOL wasPlaying = !self.screen.paused;
    if (wasPlaying) [self pauseGame];
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"New iCloud save available"
        message:@"Restart the game to use the newer save. Unsaved progress in this session will be lost."
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Keep playing" style:UIAlertActionStyleCancel
        handler:^(UIAlertAction*) { if (wasPlaying) [self startGame]; }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Restart and sync" style:UIAlertActionStyleDefault
        handler:^(UIAlertAction*) {
            [audioEngine stop];
            audioPlayer = nil;
            audioEngine = nil;
            video.waitIdle();
            { remasked_save_bookmark(-1); retro_unload_game(); }
            retro_deinit();
            video.stop();
            hardware = {};
            negotiation = {};
            self.live = NO;
            self.frames = 0;
            self.last = 0;
            [self.start setTitle:@"Start game" forState:UIControlStateNormal];
            [self refreshSavesAfterForeground];
        }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)backUpDriveSaves {
    if (!self.live || self.syncingDrive || !Preference("ICloudDriveEnabled", 1)) return;
    using namespace ReMaskedDrive;
    self.syncingDrive = YES;
    UIApplication* app = UIApplication.sharedApplication;
    __block UIBackgroundTaskIdentifier background = UIBackgroundTaskInvalid;
    void (^finish)(void) = ^{
        if (background == UIBackgroundTaskInvalid) return;
        [app endBackgroundTask:background];
        background = UIBackgroundTaskInvalid;
    };
    background = [app beginBackgroundTaskWithName:@"ReMasked save sync" expirationHandler:finish];
    ReMaskedDrive::Sync(self.root, nil, Resolution::Ask, ^(Result) {
        self.syncingDrive = NO;
        finish();
        if (self.foregroundSaveCheckPending) [self refreshSavesAfterForeground];
    }, Content::AzaharBackup);
}
#else
#if defined(REMASKED_TV_CLOUD_CONTAINER)
- (void)updateTVCloud {
    if (UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return;
    ReMaskedTVCloudTick(!self.live);
    char status[512]{};
    ReMaskedTVCloudStatus(status, sizeof(status));
    NSString* message = @(status);
    if (![message isEqualToString:self.tvCloudLastStatus]) {
        self.tvCloudLastStatus = message;
        if ([self.presentedViewController isKindOfClass:ReMaskedSettingsPanel.class])
            [(ReMaskedSettingsPanel*)self.presentedViewController refreshSettings];
    }
}
- (void)prepareDriveSaves {
    __weak ReMaskedPrototype* host = self;
    [NSTimer scheduledTimerWithTimeInterval:1.0 repeats:YES block:^(NSTimer* timer) {
        ReMaskedPrototype* app = host;
        if (app) [app updateTVCloud]; else [timer invalidate];
    }];
    [self updateTVCloud];
}
- (void)refreshSavesAfterForeground {
    self.foregroundSaveCheckPending = NO;
    ReMaskedTVCloudRequest();
    [self updateTVCloud];
}
#else
- (void)prepareDriveSaves {}
- (void)refreshSavesAfterForeground {}
#endif
- (void)offerCloudSaveReload {}
- (void)backUpDriveSaves { [self backUpLocalSaves]; }

- (NSString*)localSaveBackupKey {
    return EuropeanPreview ? @"ReMasked.TV.PermanentSaves.EUR" : @"ReMasked.TV.PermanentSaves.USA";
}

- (void)backUpLocalSaves {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    NSString* key = [self localSaveBackupKey];
    NSDictionary* previous = [defaults dictionaryForKey:key];
    NSMutableDictionary* snapshot = [previous mutableCopy] ?: [NSMutableDictionary new];
    for (unsigned i = 0; i < 3; ++i) {
        NSString* name = [NSString stringWithFormat:@"save%u.bin", i];
        NSURL* slot = [self.saveDirectory URLByAppendingPathComponent:name];
        NSNumber* size = nil;
        if (![slot getResourceValue:&size forKey:NSURLFileSizeKey error:nil] || size.unsignedIntegerValue != 79384)
            continue;
        NSData* contents = [NSData dataWithContentsOfURL:slot];
        if (contents.length == 79384) snapshot[name] = contents;
    }
    if (snapshot.count && ![snapshot isEqualToDictionary:previous]) {
        [defaults setObject:snapshot forKey:key];
#if defined(REMASKED_TV_CLOUD_CONTAINER)
        if (ReMaskedTVCloudEnabled()) ReMaskedTVCloudCommitted();
#endif
    }
}

- (BOOL)restoreLocalSaves {
    NSDictionary* snapshot = [NSUserDefaults.standardUserDefaults dictionaryForKey:[self localSaveBackupKey]];
    if (!snapshot.count) return YES;
    NSFileManager* files = NSFileManager.defaultManager;
    NSURL* folder = self.saveDirectory;
    if (![files createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:nil error:nil]) return NO;
    for (unsigned i = 0; i < 3; ++i) {
        NSString* name = [NSString stringWithFormat:@"save%u.bin", i];
        NSData* data = snapshot[name];
        if (![data isKindOfClass:NSData.class] || data.length != 79384) continue;
        NSURL* slot = [folder URLByAppendingPathComponent:name];
        if (![files fileExistsAtPath:slot.path] && ![data writeToURL:slot options:NSDataWritingAtomic error:nil])
            return NO;
    }
    return YES;
}
#endif

- (void)settingsNotice:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Majora ReMasked"
        message:message preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [(self.presentedViewController ?: self) presentViewController:alert animated:YES completion:nil];
}

- (void)importSaves {
    if (self.live) return;
#if TARGET_OS_TV
    NSMutableArray<NSURL*>* slots = [NSMutableArray new];
    for (unsigned i = 0; i < 3; ++i) {
        NSURL* slot = [self.documents URLByAppendingPathComponent:[NSString stringWithFormat:@"save%u.bin", i]];
        if ([NSFileManager.defaultManager fileExistsAtPath:slot.path]) [slots addObject:slot];
    }
    if (slots.count) [self stageSaveImport:slots];
    else [self settingsNotice:@"Transfer your save slots from your Mac, then select Import saves."];
#else
    self.pickerPurpose = @"saves";
    UIDocumentPickerViewController* picker =
        [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeData] asCopy:NO];
    picker.allowsMultipleSelection = YES;
    picker.delegate = self;
    [(self.presentedViewController ?: self) presentViewController:picker animated:YES completion:nil];
#endif
}

- (void)exportSaves {
    if (self.live) return;
    NSMutableArray<NSURL*>* files = [NSMutableArray array];
    for (unsigned i = 0; i < 3; ++i) {
        NSURL* slot = [self.saveDirectory URLByAppendingPathComponent:[NSString stringWithFormat:@"save%u.bin", i]];
        if ([NSFileManager.defaultManager fileExistsAtPath:slot.path]) [files addObject:slot];
    }
    if (!files.count) { [self settingsNotice:@"There are no save slots to export."]; return; }
#if TARGET_OS_TV
    NSFileManager* manager = NSFileManager.defaultManager;
    NSURL* directory = [self.documents URLByAppendingPathComponent:@"Exported Saves" isDirectory:YES];
    NSError* error = nil;
    if (![manager createDirectoryAtURL:directory withIntermediateDirectories:YES attributes:nil error:&error]) {
        [self settingsNotice:error.localizedDescription];
        return;
    }
    for (NSURL* source in files) {
        NSData* data = [NSData dataWithContentsOfURL:source options:0 error:&error];
        if (!data || ![data writeToURL:[directory URLByAppendingPathComponent:source.lastPathComponent]
                              options:NSDataWritingAtomic error:&error]) {
            [self settingsNotice:error.localizedDescription];
            return;
        }
    }
    [self settingsNotice:@"Saves are ready to copy to your Mac from Exported Saves."];
#else
    UIDocumentPickerViewController* picker =
        [[UIDocumentPickerViewController alloc] initForExportingURLs:files asCopy:YES];
    [(self.presentedViewController ?: self) presentViewController:picker animated:YES completion:nil];
#endif
}

- (void)stageSaveImport:(NSArray<NSURL*>*)urls {
    if (self.live || !urls.count) return;
    if (![NSFileManager.defaultManager fileExistsAtPath:self.saveDirectory.path]) {
        [self settingsNotice:@"Start the game once to initialize its save storage, then reopen the app and import from startup Settings."];
        return;
    }
    NSMutableDictionary<NSString*, NSData*>* slots = [NSMutableDictionary dictionary];
    for (NSURL* url in urls) {
        NSString* name = url.lastPathComponent;
        if (![@[@"save0.bin", @"save1.bin", @"save2.bin"] containsObject:name] || slots[name]) {
            [self settingsNotice:@"Choose distinct save0.bin, save1.bin or save2.bin files."];
            return;
        }
        const BOOL access = [url startAccessingSecurityScopedResource];
        __block NSData* slot;
        NSFileCoordinator* coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
        [coordinator coordinateReadingItemAtURL:url options:0 error:nil byAccessor:^(NSURL* file) {
            NSNumber* size;
            if ([file getResourceValue:&size forKey:NSURLFileSizeKey error:nil] && size.unsignedIntegerValue == 79384)
                slot = [NSData dataWithContentsOfURL:file];
        }];
        if (access) [url stopAccessingSecurityScopedResource];
        if (slot.length != 79384) {
            [self settingsNotice:@"One of the selected files is unreadable or is an invalid MM3D save slot."];
            return;
        }
        slots[name] = slot;
    }
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Import saves?"
        message:@"The selected slots will replace any saves in the same slots. Existing copies will be kept in Save Backups."
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Import" style:UIAlertActionStyleDefault handler:^(UIAlertAction*) {
        NSFileManager* files = NSFileManager.defaultManager;
        NSURL* backup = [[self.root URLByAppendingPathComponent:@"Save Backups" isDirectory:YES]
            URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
        NSError* error;
        if (![files createDirectoryAtURL:backup withIntermediateDirectories:YES attributes:nil error:&error]) {
            [self settingsNotice:error.localizedDescription];
            return;
        }
        for (NSString* name in slots) {
            NSURL* target = [self.saveDirectory URLByAppendingPathComponent:name];
            if ([files fileExistsAtPath:target.path] &&
                ![files copyItemAtURL:target toURL:[backup URLByAppendingPathComponent:name] error:&error]) {
                [self settingsNotice:error.localizedDescription];
                return;
            }
        }
        NSMutableArray<NSString*>* written = [NSMutableArray array];
        for (NSString* name in slots) {
            NSURL* target = [self.saveDirectory URLByAppendingPathComponent:name];
            if (![slots[name] writeToURL:target options:NSDataWritingAtomic error:&error]) {
                for (NSString* previous in written) {
                    NSURL* path = [self.saveDirectory URLByAppendingPathComponent:previous];
                    NSData* original = [NSData dataWithContentsOfURL:[backup URLByAppendingPathComponent:previous]];
                    if (original) [original writeToURL:path options:NSDataWritingAtomic error:nil];
                    else [files removeItemAtURL:path error:nil];
                }
                [self settingsNotice:error.localizedDescription];
                return;
            }
            [written addObject:name];
        }
        [self settingsNotice:@"Selected save slots imported."];
#if TARGET_OS_TV
        [self backUpLocalSaves];
#endif
    }]];
    [(self.presentedViewController ?: self) presentViewController:alert animated:YES completion:nil];
}

#if !TARGET_OS_TV
- (void)documentPicker:(UIDocumentPickerViewController*)picker didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    if ([self.pickerPurpose isEqualToString:@"model"]) {
        dispatch_async(dispatch_get_main_queue(), ^{ if (urls.count) [self installPreparedModel:urls.firstObject]; });
        return;
    }
    if ([self.pickerPurpose isEqualToString:@"saves"]) {
        dispatch_async(dispatch_get_main_queue(), ^{ [self stageSaveImport:urls]; });
        return;
    }
    if ([self.pickerPurpose isEqualToString:@"translation"]) {
        dispatch_async(dispatch_get_main_queue(), ^{ if (urls.count) [self installTranslationPack:urls.firstObject]; });
        return;
    }
    [self importROM:urls.firstObject];
}
#endif
- (std::filesystem::path)translationLoadDir {
    NSURL* loadURL = [self.root URLByAppendingPathComponent:@"Azahar/load" isDirectory:YES];
    return std::filesystem::path(loadURL.fileSystemRepresentation);
}
- (void)chooseTranslationPack {
    if (self.live) return;
#if TARGET_OS_TV
    NSURL* incoming = [self.documents URLByAppendingPathComponent:@"TranslationPack" isDirectory:YES];
    BOOL isDir = NO;
    if ([NSFileManager.defaultManager fileExistsAtPath:incoming.path isDirectory:&isDir] && isDir) {
        [self installTranslationPack:incoming];
    } else {
        [self settingsNotice:@"Transfer your extracted translation folder (containing romfs/ or message/) from your Mac as TranslationPack, then select Import translation pack again."];
    }
#else
    auto picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeFolder] asCopy:NO];
    picker.delegate = self;
    self.pickerPurpose = @"translation";
    [(self.presentedViewController ?: self) presentViewController:picker animated:YES completion:nil];
#endif
}
- (void)installTranslationPack:(NSURL*)folderURL {
    if (!folderURL || self.live) return;
    const std::filesystem::path loadDir = [self translationLoadDir];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const BOOL access = [folderURL startAccessingSecurityScopedResource];
        const auto result = MM3D::TranslationPack::InstallFromDirectory(
            std::filesystem::path(folderURL.fileSystemRepresentation), loadDir);
        if (access) [folderURL stopAccessingSecurityScopedResource];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!result.ok) {
                [self settingsNotice:[NSString stringWithUTF8String:result.error.c_str()]];
                return;
            }
            NSString* message = [NSString stringWithFormat:@"Installed %s (%zu files). Start the game to use the new translation.",
                result.pack_name.c_str(), result.copied_files];
            if (result.skipped_protected > 0) {
                message = [message stringByAppendingFormat:@" %zu ReMasked HUD layout(s) preserved.", result.skipped_protected];
            }
            [self settingsNotice:message];
            if ([self.presentedViewController isKindOfClass:ReMaskedSettingsPanel.class]) {
                [(ReMaskedSettingsPanel*)self.presentedViewController refreshSettings];
            }
        });
    });
}
- (void)removeTranslationPack {
    if (self.live) return;
    const bool ok = MM3D::TranslationPack::RemoveActive([self translationLoadDir]);
    [self settingsNotice:ok ? @"Custom translation pack removed." : @"Could not remove the installed translation pack."];
    if ([self.presentedViewController isKindOfClass:ReMaskedSettingsPanel.class]) {
        [(ReMaskedSettingsPanel*)self.presentedViewController refreshSettings];
    }
}
- (void)importROM:(NSURL*)inputURL {
    if (!inputURL) return;
    if (self.live || self.importingROM || self.syncingDrive) return;
    self.importingROM = YES;
    self.status.text = @"Checking the cartridge…";
    NSURL* documents = self.documents;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const BOOL access = [inputURL startAccessingSecurityScopedResource];
        NSString* failure = DiagnoseAppleROM(inputURL);
        const auto title = failure ? 0ULL : CartridgeProgramID(inputURL);
        const bool european = title == 0x0004000000125600ULL;
        NSURL* root = european ? [documents URLByAppendingPathComponent:@"European Rev 1" isDirectory:YES] : documents;
        NSURL* destination = [root URLByAppendingPathComponent:@"Majora.cci"];
        NSFileManager* files = NSFileManager.defaultManager;
        if (!failure && !european && title != 0x0004000000125500ULL) {
            failure = @"Choose a decrypted USA Rev 1 or European Rev 1 cartridge.";
        } else if (!failure && (![files fileExistsAtPath:destination.path]
#if TARGET_OS_TV
                   || !TVPresentationReady(root)
#endif
                   )) {
#if TARGET_OS_TV
            const BOOL installed = [files fileExistsAtPath:destination.path];
            failure = PrepareAppleROM(installed ? destination : inputURL, root, documents,
                                      installed ? nil : destination, european);
#else
            if (european) {
                failure = PrepareAppleROM(inputURL, root, documents, destination, true);
            } else {
                NSError* error = nil;
                if (![files copyItemAtURL:inputURL toURL:destination error:&error])
                    failure = error.localizedDescription ?: @"Could not copy the selected cartridge.";
            }
#endif
        }
        if (access) [inputURL stopAccessingSecurityScopedResource];
        dispatch_async(dispatch_get_main_queue(), ^{
            self.importingROM = NO;
            self.status.text = failure ?: (european ? @"European Rev 1 ready" : @"USA Rev 1 ready");
            if (failure && self.presentedViewController) [self settingsNotice:failure];
            if (!failure) {
                [self selectCartridgeRegion:european];
                if ([self.presentedViewController isKindOfClass:ReMaskedSettingsPanel.class]) {
                    [self dismissViewControllerAnimated:NO completion:^{ [self openSettings]; }];
                }
            }
        });
    });
}
- (void)startGame {
    if (self.importingROM) return;
    if (self.syncingDrive && !self.live) return;
    if (self.live) {
#if TARGET_OS_TV
        self.controllerUserInteractionEnabled = gameplayController() == nil;
#endif
        launcherConfirmHeldOnStart = gameplayController().extendedGamepad.buttonA.pressed;
        [self stopLauncherInput];
        self.bottomTouchView.hidden = !airPlayDual;
        self.launcher.hidden = YES; [self showTouch]; self.screen.paused = NO;
        [self updateAirPlayIdleTimer];
        return;
    }
    if (![NSFileManager.defaultManager fileExistsAtPath:self.rom.path]) { [self chooseROM]; return; }
#if TARGET_OS_TV
    if (!TVPresentationReady(self.root)) {
        NSURL* rom = self.rom;
        NSURL* root = self.root;
        const bool european = EuropeanPreview;
        NSURL* source = [NSFileManager.defaultManager fileExistsAtPath:
            [TVTestContent() URLByAppendingPathComponent:@"restoration/code.bps"].path]
            ? TVTestContent() : self.documents;
        self.importingROM = YES;
        self.status.text = @"Preparing the ReMasked single-screen layout…";
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSString* error = PrepareAppleROM(rom, root, source, nil, european);
            dispatch_async(dispatch_get_main_queue(), ^{
                self.importingROM = NO;
                self.status.text = error;
                if (error) [self settingsNotice:error];
                else [self startGame];
            });
        });
        return;
    }
    if (!EuropeanPreview && Preference("CustomTextures", DefaultCustomTextures()) && DefaultCustomTextures())
        setenv("REMASKED_TV_TEXTURE_ROOT", TVTexturePack().fileSystemRepresentation, 1);
    else
        unsetenv("REMASKED_TV_TEXTURE_ROOT");
    if (![self restoreLocalSaves]) {
        [self settingsNotice:@"Could not recover local saves. Try again before starting the game."];
        return;
    }
#if defined(REMASKED_TV_CLOUD_CONTAINER)
    ReMaskedTVCloudTick(true);
    if (ReMaskedTVCloudBusy() || ReMaskedTVCloudConflict()) {
        [self settingsNotice:ReMaskedTVCloudConflict()
            ? @"Choose which saves to keep in Settings → Data."
            : @"iCloud is checking for newer saves. Try again when the check finishes."];
        return;
    }
#endif
#endif
    unsetenv("REMASKED_NATIVE_60_PATCH");
    if (!EuropeanPreview && Preference("Native60FPS", 0)) {
        NSURL* caches = [NSFileManager.defaultManager URLForDirectory:NSCachesDirectory
            inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:nil];
        NSURL* patch = [caches URLByAppendingPathComponent:@"rf-60.ips"];
        if (!VerifiedTimingPatch([NSData dataWithContentsOfURL:patch])) {
            self.status.text = @"Downloading the 60 FPS timing patch…";
            self.importingROM = YES;
            NSURL* url = [NSURL URLWithString:@"https://raw.githubusercontent.com/rfandango/azahar-rf/"
                @"9fa3232b1418edb486df56f03bafdebbffccad81/src/android/app/src/main/assets/"
                @"bundled_mods/0004000000125500/fps60/code_pr.ips"];
            [[NSURLSession.sharedSession dataTaskWithURL:url completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                const BOOL ok = !error && [(NSHTTPURLResponse*)response statusCode] == 200 &&
                    VerifiedTimingPatch(data) && [data writeToURL:patch atomically:YES];
                dispatch_async(dispatch_get_main_queue(), ^{
                    self.importingROM = NO;
                    if (ok) [self startGame];
                    else self.status.text = @"Could not download and verify the 60 FPS patch. Retry or select 30 FPS in Graphics.";
                });
            }] resume];
            return;
        }
        setenv("REMASKED_NATIVE_60_PATCH", patch.fileSystemRepresentation, 1);
    }
    RefreshInstalledHudButtons(self.root,
        [NSBundle.mainBundle.resourceURL URLByAppendingPathComponent:@"EuropeanSetup"]);
    coreMessage.clear();
    const bool software = Preference("SoftwareRenderer", 0);
    [self updateTouchPicture];
    options = {
        {"citra_graphics_api",software?"Software":"Vulkan"},
        {"citra_use_fastinterp","enabled"},{"citra_layout_option",airPlayDual ? "default" : "single_screen"},
        {"citra_use_hw_shader","enabled"},{"citra_use_disk_shader_cache","enabled"},
        {"citra_resolution_factor","1"},{"citra_custom_textures","enabled"},
        {"citra_use_libretro_save_path","LibRetro Default"},{"citra_enable_motion","enabled"},
        {"citra_enable_touch_touchscreen",airPlayDual ? "enabled" : "disabled"},{"citra_enable_mouse_touchscreen","disabled"},
        {"citra_analog_function","c_stick"}
    };
    UpdateGraphicsOptions();
#if TARGET_OS_TV
    const CGRect pictureBounds = video.picture(self.screen.bounds);
    NSLog(@"REMASKED_TV_GRAPHICS resolution_factor=%s textures=%s filter=%s picture=%.0fx%.0f screen=%.0fx%.0f",
          options["citra_resolution_factor"].c_str(),
          std::getenv("REMASKED_TV_TEXTURE_ROOT") ? "pack" : "HUD only",
          options["citra_texture_filter"].c_str(), pictureBounds.size.width, pictureBounds.size.height,
          self.view.bounds.size.width, self.view.bounds.size.height);
#endif
    optionsChanged = false;
    retro_set_environment(environment);
    retro_set_input_poll([]{});
    retro_set_input_state(input);
    retro_set_video_refresh([](const void* data, unsigned w, unsigned h, size_t pitch) {
        if (data != RETRO_HW_FRAME_BUFFER_VALID) video.softwareFrame(data,w,h,pitch);
    });
    retro_set_audio_sample([](int16_t left,int16_t right) { int16_t in[]={left,right}; audio(in,1); });
    retro_set_audio_sample_batch(audio);
    retro_init();
    const retro_game_info game{ self.rom.fileSystemRepresentation,nullptr,0,nullptr };
    const bool loaded = retro_load_game(&game);
    if (!loaded || (!software && (!hardware.context_reset || !video.start(negotiation)))) {
        if (loaded) { remasked_save_bookmark(-1); retro_unload_game(); }
        retro_deinit();
        video.stop();
        self.status.text = coreMessage.empty() ? @"Azahar could not start the renderer" : @(coreMessage.c_str());
        return;
    }
    if (!software) hardware.context_reset();
    retro_system_av_info info{};
    retro_get_system_av_info(&info);
    const double rate = info.timing.sample_rate > 0 ? info.timing.sample_rate : 32768;
    audioFormat = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:rate channels:2];
    audioEngine = [AVAudioEngine new];
    audioPlayer = [AVAudioPlayerNode new];
    [audioEngine attachNode:audioPlayer];
    [audioEngine connect:audioPlayer to:audioEngine.mainMixerNode format:audioFormat];
    [AVAudioSession.sharedInstance setCategory:AVAudioSessionCategoryAmbient error:nil];
    [AVAudioSession.sharedInstance setActive:YES error:nil];
    audioPlayer.volume = Preference("Muted", 0) ? 0.f
        : std::clamp(Preference("Volume", 100), 0, 100) / 100.f;
    if ([audioEngine startAndReturnError:nil]) [audioPlayer play];
    else audioPlayer = nil;
    startDeviceMotion();
    loadMotionCalibration();
    self.live = YES;
    launcherConfirmHeldOnStart = gameplayController().extendedGamepad.buttonA.pressed;
    [self stopLauncherInput];
    self.start.enabled = YES;
    [self.start setTitle:@"Resume game" forState:UIControlStateNormal];
    self.launcher.hidden = YES;
    self.bottomTouchView.hidden = !airPlayDual;
    [self showTouch];
    self.screen.preferredFramesPerSecond = info.timing.fps > 0 ? std::clamp((int)lround(info.timing.fps),30,60) : 60;
#if TARGET_OS_TV
    self.thirtyFPS = EuropeanPreview || !Preference("Native60FPS", 0);
    self.controllerUserInteractionEnabled = gameplayController() == nil;
#endif
    self.screen.paused = NO;
    [self updateAirPlayIdleTimer];
    NSLog(@"REMASKED_AZAHAR_START Vulkan=%d coreHz=%.2f", !software,info.timing.fps);
}
- (void)pauseGame {
    self.screen.paused = YES;
#if TARGET_OS_TV
    self.controllerUserInteractionEnabled = YES;
#endif
    [self updateAirPlayIdleTimer];
    self.bottomTouchView.hidden = YES;
    [self.bottomTouchView cancelTouch];
#if !TARGET_OS_TV
    ReMaskedIOS_SetTouchControlsMenuVisible(1);
#endif
    ReMaskedAzaharPublishTouchHud(nullptr);
    ReMaskedAzaharReleaseTouch();
    self.status.text = @"Game paused";
    self.launcher.hidden = NO;
    [self startLauncherInput];
    self.last = 0;
}
- (void)openSettings {
    if (self.presentedViewController) return;
    if (self.live) [self pauseGame];
    __weak ReMaskedPrototype* host = self;
    ReMaskedSettingsPanel* panel =
        [[ReMaskedSettingsPanel alloc] initWithDocument:[self settingsDocument]
            input:menuControllerInput inGame:self.live close:^{
            settingsBackHeldOnResume = gameplayController().extendedGamepad.buttonB.pressed;
            if (host.live) {
                host.settingsButtonHeld = settingsBindingPressed();
                [host startGame];
                [host offerCloudSaveReload];
            }
        }];
    panel.trackerCartridge=self.rom;
    if (self.live) [panel setControllerCloseBinding:settingsBindingPressed initiallyHeld:settingsBindingPressed()];
    panel.modalPresentationStyle = UIModalPresentationFullScreen;
    [self presentViewController:panel animated:NO completion:nil];
    NSLog(@"REMASKED_AZAHAR_SETTINGS running=%d",self.live);
}

- (void)calibrateMotion {
    const NSInteger activeSource = motionSource ? motionSource : Preference("MotionDevice", TARGET_OS_TV ? 2 : 3);
    GCController* connected = gameplayController();
    GCMotion* controllerSensors = controllerMotion(connected);
#if TARGET_OS_TV
    const bool external = true;
#else
    const bool external = (activeSource == 2) || (activeSource == 3 && controllerSensors != nil);
#endif
    GCController* controller = external ? connected : nil;
    GCMotion* sensors = external ? controllerSensors : nil;
    if (!external) startDeviceMotion();

    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Calibrate motion"
        message:@"Keep the device or controller still." preferredStyle:UIAlertControllerStyleAlert];
    [self.presentedViewController presentViewController:alert animated:YES completion:nil];
    bool available = sensors != nil;
#if !TARGET_OS_TV
    if (!external) available = motion.deviceMotionAvailable;
#endif
    if (!available) {
        alert.message = external ? @"Connect a controller with motion sensors." : @"Device motion is unavailable.";
        [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        return;
    }

    __block NSTimer* timer;
    __block unsigned samples = 0;
    __block double stamp = 0;
    __block bool hasRef = false;
    auto ref = std::make_shared<std::array<double, 3>>();
    auto sum = std::make_shared<std::array<double, 3>>();
    const auto deadline = CACurrentMediaTime() + 3;
    __weak UIAlertController* weakAlert = alert;
    [alert addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction*) {
        [timer invalidate];
        timer = nil;
    }]];
    timer = [NSTimer scheduledTimerWithTimeInterval:.025 repeats:YES block:^(NSTimer* tick) {
        auto dialog = weakAlert;
#if TARGET_OS_TV
        const auto rotation = sensors.rotationRate;
        const bool present = [GCController.controllers containsObject:controller];
        if (present) {
#else
        CMDeviceMotion* state = external ? nil : motion.deviceMotion;
        const auto rotation = external ? CMRotationRate{sensors.rotationRate.x, sensors.rotationRate.y,
            sensors.rotationRate.z} : state.rotationRate;
        const bool present = external ? [GCController.controllers containsObject:controller] : state != nil;
        if (present && (external || stamp != state.timestamp)) {
            stamp = state.timestamp;
#endif
            if (!hasRef) {
                (*ref) = {rotation.x, rotation.y, rotation.z};
                hasRef = true;
            }
            const double mag = std::hypot(rotation.x, rotation.y, rotation.z);
            const double delta = std::hypot(rotation.x - (*ref)[0], rotation.y - (*ref)[1], rotation.z - (*ref)[2]);
            if (mag < .35 && delta < .06) {
                ++samples;
                (*sum)[0] += rotation.x;
                (*sum)[1] += rotation.y;
                (*sum)[2] += rotation.z;
            } else {
                samples = 0;
                sum->fill(0);
                (*ref) = {rotation.x, rotation.y, rotation.z};
            }
        }
        if (dialog && samples < 40 && CACurrentMediaTime() < deadline) return;
        [tick invalidate];
        timer = nil;
        if (!dialog) return;
        if (samples >= 40) {
            const int slot = external ? 1 : 0;
            auto& bias = motionCalibration[slot];
            for (unsigned i = 0; i < 3; ++i) bias[i] = (*sum)[i] / samples;
            motionConditioners[slot].ResetAutoBias();
            [NSUserDefaults.standardUserDefaults setObject:@[@(bias[0]), @(bias[1]), @(bias[2])]
                forKey:motionCalibrationKey(external)];
            dialog.message = @"Calibration complete.";
        } else {
            dialog.message = @"No steady motion samples. Close this message and try again.";
        }
    }];
}

- (Menu::Document)settingsDocument {
    Menu::Document document;
    document.CategorySidebar = true;
    document.BackClosesFromRows = true;
    std::array tabs{Menu::Tab{"General", {}}, Menu::Tab{"Controls", {}}, Menu::Tab{"Touch", {}},
                    Menu::Tab{"Graphics", {}}, Menu::Tab{"Audio", {}}, Menu::Tab{"HUD", {}},
                    Menu::Tab{"Quality of Life", {}}, Menu::Tab{"Models", {}}, Menu::Tab{"About", {}},
                    Menu::Tab{"Data", {}}};
    auto& [generalTab, controlsTab, touchTab, graphicsTab, audioTab, hudTab, qualityTab, modelsTab,
           aboutTab, dataTab] = tabs;
    const auto percent = [](int value) { return std::to_string(value) + "%"; };
    const auto multiplier = [](int value) {
        char text[24];
        std::snprintf(text, sizeof(text), "%.2f×", value / 100.f);
        return std::string(text);
    };
    const auto settingsChanged = [] { LoadGamePreferences(); };
    const auto stopped = [self] { return !self.live && !self.syncingDrive; };
    const auto heading = [](const char* name) {
        Menu::Row row;
        row.Kind = Menu::RowKind::Heading;
        row.Key = name;
        return row;
    };
    const auto action = [](const char* name, const char* help, std::function<void()> run) {
        Menu::Row row;
        row.Kind = Menu::RowKind::Action;
        row.Key = name;
        row.Help = help;
        row.Activate = [run] { run(); return Menu::WriteResult{}; };
        return row;
    };
    const auto info = [](const char* name, std::string value) {
        Menu::Row row;
        row.Kind = Menu::RowKind::Info;
        row.Key = name;
        row.Text = std::move(value);
        return row;
    };

    generalTab.Rows.push_back(heading("Appearance"));
    auto menuSize = PreferenceRow("MenuScale", "Menu size", 100, 50, 125, {}, multiplier);
    generalTab.Rows.push_back(std::move(menuSize));
    generalTab.Rows.push_back(action("Reset menu size", "", [] { SavePreference("MenuScale",100); }));

    controlsTab.Rows.push_back(heading("Game prompts"));
    controlsTab.Rows.push_back(PreferenceToggle("HideItemMenuPrompts", "Hide item menu button prompts", false,
                                             settingsChanged));
    if (!EuropeanPreview) controlsTab.Rows.push_back(PreferenceToggle("SingleScreenInstructions", "Single-screen game instructions", true,
                                             settingsChanged));
    if (!EuropeanPreview) controlsTab.Rows.push_back(PreferenceToggle("ControllerNeutralItemPrompts", "Controller neutral item prompts", true,
                                             settingsChanged));
    controlsTab.Rows.push_back(heading("Controller bindings"));
    for (const auto& binding : Controller::Bindings) {
        auto row = PreferenceRow(ControllerPreference(binding), binding.label, binding.defaultButton,
                                 0, Controller::Count - 1, settingsChanged);
        row.Kind = Menu::RowKind::Choice;
        row.Choices.assign(Controller::Names.begin(), Controller::Names.end());
        row.Help = "Assign a physical controller button. Home availability depends on the controller.";
        auto read = std::move(row.Read);
        row.Read = [read] {
            const auto buttons = Controller::ChoiceButtons(nintendoController(gameplayController()));
            return int(std::find(buttons.begin(), buttons.end(), read()) - buttons.begin());
        };
        auto write = std::move(row.Write);
        row.Write = [write](int index) {
            const auto buttons = Controller::ChoiceButtons(nintendoController(gameplayController()));
            if (index < 0 || index >= int(buttons.size()))
                return Menu::WriteResult{"Unknown controller button", true};
            return write(buttons[index]);
        };
        controlsTab.Rows.push_back(std::move(row));
    }
    controlsTab.Rows.push_back(action("Restore ReMasked controller layout",
        "Resets button assignments. Bumpers use items I and II, and triggers target and shield.", [] {
            for (const auto& binding : Controller::Bindings)
                SavePreference(ControllerPreference(binding).c_str(), binding.defaultButton);
            LoadGamePreferences();
        }));
    controlsTab.Rows.push_back(heading("Sticks and triggers"));
    controlsTab.Rows.push_back(PreferenceRow("MovementStickDeadZone", "Movement stick dead zone", 0, 0, 50, settingsChanged, percent));
    controlsTab.Rows.push_back(PreferenceRow("CameraStickDeadZone", "Camera stick dead zone", 0, 0, 50, settingsChanged, percent));
    controlsTab.Rows.push_back(PreferenceRow("TriggerDeadZone", "Trigger dead zone", 0, 0, 50, settingsChanged, percent));
#if TARGET_OS_TV
    const auto motionStart = controlsTab.Rows.size();
    controlsTab.Rows.push_back(heading("Controller gyro"));
#else
    controlsTab.Rows.push_back(heading("Gyro & motion"));
#endif
    const int legacyGyroFallback = std::clamp(Preference("GyroSensitivity", 100), 25, 400);
    auto gyroX = PreferenceRow("GyroSensitivityX", "Horizontal sensitivity", legacyGyroFallback, 25, 400, settingsChanged, percent);
    gyroX.Step = 5;
    controlsTab.Rows.push_back(std::move(gyroX));
    auto gyroY = PreferenceRow("GyroSensitivityY", "Vertical sensitivity", legacyGyroFallback, 25, 400, settingsChanged, percent);
    gyroY.Step = 5;
    controlsTab.Rows.push_back(std::move(gyroY));
    auto gyroDeadzone = PreferenceRow("GyroDeadzone", "Gyro dead zone", 10, 0, 50, settingsChanged, percent);
    gyroDeadzone.Step = 1;
    gyroDeadzone.Help = "Ignores tiny resting tremor and residual drift (default 10%).";
    controlsTab.Rows.push_back(std::move(gyroDeadzone));
    auto gyroAutoZeroRow = PreferenceToggle("GyroAutoZero", "Auto-zero resting drift", true, settingsChanged);
    gyroAutoZeroRow.Help = "Continuously zeroes out resting bias while the controller is held still.";
    controlsTab.Rows.push_back(std::move(gyroAutoZeroRow));
    controlsTab.Rows.push_back(action("Calibrate motion", "Keep the device or motion controller still.",
                                  [self] { [self calibrateMotion]; }));
    controlsTab.Rows.push_back(heading("Aiming"));
    auto aim = PreferenceToggle("StickOnly", "Aim source", false, settingsChanged);
    aim.Kind = Menu::RowKind::Choice;
    aim.Choices = {"Automatic (stick + motion)", "Right stick"};
    aim.Read = [] { return int(Preference("MotionSource", TARGET_OS_TV ? 2 : 3) == 0); };
    aim.Write = [settingsChanged](int index) {
        const int fallbackDevice = TARGET_OS_TV ? 2 : 3;
        if (index == 1 && Preference("MotionSource", fallbackDevice) != 0)
            SavePreference("MotionDevice", Preference("MotionSource", fallbackDevice));
        SavePreference("MotionSource", index == 1 ? 0 : Preference("MotionDevice", fallbackDevice));
        settingsChanged();
        return Menu::WriteResult{};
    };
    controlsTab.Rows.push_back(std::move(aim));
#if !TARGET_OS_TV
    auto motionDevice = PreferenceToggle("MotionDevice", "Motion device", false, settingsChanged);
    motionDevice.Kind = Menu::RowKind::Choice;
    motionDevice.Choices = {"Auto (controller → device)", "Built-in device", "External controller"};
    motionDevice.Read = [] {
        const int source = Preference("MotionSource", 3);
        const int effective = source ? source : Preference("MotionDevice", 3);
        if (effective == 1) return 1;
        if (effective == 2) return 2;
        return 0;
    };
    motionDevice.Write = [settingsChanged](int index) {
        const int stored = (index == 1) ? 1 : (index == 2 ? 2 : 3);
        SavePreference("MotionDevice", stored);
        SavePreference("MotionSource", stored);
        settingsChanged();
        return Menu::WriteResult{};
    };
    motionDevice.Available = [] { return Preference("MotionSource", 3) != 0; };
    motionDevice.UnavailableReason = "Choose Automatic (stick + motion) first.";
    controlsTab.Rows.push_back(std::move(motionDevice));
#endif
    controlsTab.Rows.push_back(PreferenceToggle("InvertMotionX", "Invert aim X", false, settingsChanged));
    controlsTab.Rows.push_back(PreferenceToggle("InvertMotionY", "Invert aim Y", false, settingsChanged));
#if TARGET_OS_TV
    std::rotate(controlsTab.Rows.begin(), controlsTab.Rows.begin() + motionStart, controlsTab.Rows.end());
#endif
#if !TARGET_OS_TV
    touchTab.Rows.push_back(heading("Touch controls"));
    touchTab.Rows.push_back(PreferenceToggle("TouchVisible", "Show touch controls", true, settingsChanged));
    touchTab.Rows.push_back(PreferenceRow("TouchOpacity", "Touch-control opacity", 28, 0, 100, {}, percent));
    auto touchSize = PreferenceRow("TouchScale", "Touch-control size", 100, 50, 200, {}, percent);
    touchSize.Step = 10;
    touchTab.Rows.push_back(std::move(touchSize));
    touchTab.Rows.push_back(PreferenceToggle("TouchVibration", "Touch vibration", false, settingsChanged));
    touchTab.Rows.push_back(PreferenceToggle("HideWithController", "Hide with a controller", false));
    auto edit = action("Edit touch-control placement", "Move or resize controls for the current orientation.", [self] {
        [self.presentedViewController dismissViewControllerAnimated:NO completion:^{ [self editTouchLayout]; }];
    });
    edit.Available = [self] { return self.live && !airPlayDual; };
    edit.UnavailableReason = airPlayDual ? "Top Screen mode keeps the controls beside the 3DS screen."
        : "Start the game to edit the current touch layout.";
    touchTab.Rows.push_back(std::move(edit));
    touchTab.Rows.push_back(action("Reset layout", "Restore the default positions in all orientations.",
                                  [] { ReMaskedAzaharResetTouchLayout(); }));
    auto stick = PreferenceRow("FixedStick", "Movement stick position", 0, 0, 1);
    stick.Kind = Menu::RowKind::Choice;
    stick.Choices = {"Fixed", "Floating"};
    stick.Read = [] { return !Preference("FixedStick", 0); };
    stick.Write = [](int value) { SavePreference("FixedStick", !value); return Menu::WriteResult{}; };
    touchTab.Rows.push_back(std::move(stick));
    auto artwork = PreferenceToggle("LandscapeArtwork", "Equipped item artwork", true, settingsChanged);
    artwork.Help = "Draws equipped items, counts, action text and D-pad artwork on landscape touch controls.";
    touchTab.Rows.push_back(std::move(artwork));
    auto face = PreferenceRow("FaceLayout", "Face layout", 0, 0, 2);
    face.Kind = Menu::RowKind::Choice;
    face.Choices = {"Nintendo diamond", "Alternate diamond", "GameCube"};
    face.Help = "Changes the placement of the on-screen face buttons.";
    touchTab.Rows.push_back(std::move(face));
    auto cameraTouch = PreferenceRow("DragLook", "Camera touch mode", 0, 0, 1);
    cameraTouch.Kind = Menu::RowKind::Choice;
    cameraTouch.Choices = {"Stick", "Drag to look"};
    touchTab.Rows.push_back(std::move(cameraTouch));
    touchTab.Rows.push_back(PreferenceToggle("ShoulderLabels", "Shoulder labels", false));
    touchTab.Rows.push_back(heading("Individual controls"));
    for (unsigned i = 0; i < TouchControlNames.size(); ++i) {
        const auto label = std::string(TouchControlNames[i]);
        const auto key = std::string("Touch.") + std::to_string(i);
        touchTab.Rows.push_back(PreferenceToggle(key + ".Visible", "Show " + label, true));
        auto size = PreferenceRow(key + ".Size", label + " size", 100, 50, 200, {}, percent);
        size.Step = 5;
        touchTab.Rows.push_back(std::move(size));
    }

#endif
    graphicsTab.Rows.push_back(heading("Display"));
    Menu::Row preset;
    preset.Key = "Performance preset";
    preset.Kind = Menu::RowKind::Choice;
    preset.Choices = {
        "720p · 30 FPS (Apple TV 4K 1st/2nd gen)",
        "960p · 60 FPS (Balanced)",
        "1200p · 60 FPS (Apple TV 4K 3rd gen / iPhone)",
        "Custom",
    };
    preset.Available = [stopped] { return stopped() && !Preference("SoftwareRenderer", 0); };
    preset.UnavailableReason = "Change the performance preset from startup Settings with Metal via MoltenVK.";
    preset.Help = "Sets both internal resolution and frame rate together. You can still fine-tune either below.";
    preset.Read = [] {
        const int res = std::clamp(Preference("Resolution", DefaultResolutionPreference), 0, MaxInternalResolutionScale - 1);
        const int fps60 = EuropeanPreview ? 0 : Preference("Native60FPS", 0);
        if (res == 2 && fps60 == 0) return 0;
        if (res == 3 && fps60 == (EuropeanPreview ? 0 : 1)) return 1;
        if (res == 4 && fps60 == (EuropeanPreview ? 0 : 1)) return 2;
        return 3;
    };
    preset.ChoiceAvailable = [](int index) {
        if (index == 3) return false;
        if (EuropeanPreview && index > 0) return false;
        return true;
    };
    preset.Write = [self](int index) {
        if (index == 0) {
            SavePreference("Resolution", 2);
            SavePreference("Native60FPS", 0);
        } else if (index == 1 && !EuropeanPreview) {
            SavePreference("Resolution", 3);
            SavePreference("Native60FPS", 1);
        } else if (index == 2 && !EuropeanPreview) {
            SavePreference("Resolution", 4);
            SavePreference("Native60FPS", 1);
        } else {
            return Menu::WriteResult{};
        }
        if (self.live) UpdateGraphicsOptions();
        return Menu::WriteResult{};
    };
    graphicsTab.Rows.push_back(std::move(preset));
    auto frameRate = PreferenceRow("Native60FPS", "Game frame rate", 0, 0, 1);
    frameRate.Kind = Menu::RowKind::Choice;
    frameRate.Choices = {"30 FPS (original)", "60 FPS"};
    frameRate.Available = [stopped] { return !EuropeanPreview && stopped(); };
    frameRate.UnavailableReason = EuropeanPreview ? "60 FPS requires USA Rev 1." :
        "Return to the launcher to change game frame rate.";
    frameRate.Read = [] { return EuropeanPreview ? 0 : Preference("Native60FPS", 0); };
    frameRate.Help = "60 FPS uses a game timing patch. The first launch downloads it.";
    graphicsTab.Rows.push_back(std::move(frameRate));
    auto picture = PreferenceRow("PictureAspect", "Aspect ratio", DefaultPictureAspect, 0, 3, [self] {
        [self.view setNeedsLayout];
        [self.view layoutIfNeeded];
    });
    picture.Kind = Menu::RowKind::Choice;
    picture.Choices = {"Original 3DS (5:3)", "16:9", "21:9", "Free"};
    picture.Help = "Choose the shape of the game picture. Free fills the display in landscape.";
    picture.Available = [] { return !Preference("SoftwareRenderer", 0); };
    picture.UnavailableReason = "Widescreen requires Metal via MoltenVK.";
    graphicsTab.Rows.push_back(std::move(picture));
    auto renderer = PreferenceRow("SoftwareRenderer", "Renderer", 0, 0, 1);
    renderer.Kind = Menu::RowKind::Choice;
    renderer.Choices = {"Metal via MoltenVK", "Software"};
    renderer.Available = stopped;
    renderer.UnavailableReason = "Change the renderer from startup Settings.";
    graphicsTab.Rows.push_back(std::move(renderer));
    graphicsTab.Rows.push_back(heading("Rendering"));
    const auto refreshGraphics = [self] { if (self.live) UpdateGraphicsOptions(); };
    auto resolution = PreferenceRow("Resolution", "Internal resolution", DefaultResolutionPreference, 0, MaxInternalResolutionScale - 1, refreshGraphics);
    resolution.Kind = Menu::RowKind::Choice;
    for (int scale = 1; scale <= MaxInternalResolutionScale; ++scale)
        resolution.Choices.push_back(std::to_string(scale) + "× · " +
            std::to_string(400 * scale) + " × " + std::to_string(240 * scale));
    resolution.Available = [] { return !Preference("SoftwareRenderer", 0); };
    resolution.UnavailableReason = "Internal resolution requires Metal via MoltenVK.";
    graphicsTab.Rows.push_back(std::move(resolution));
    auto filter = PreferenceRow("TextureFilter", "Texture filter", 0, 0, 4, refreshGraphics);
    filter.Kind = Menu::RowKind::Choice;
    filter.Choices = {"None", "Bicubic", "ScaleForce", "xBRZ", "MMPX"};
    filter.Available = [] { return !Preference("SoftwareRenderer", 0); };
    filter.UnavailableReason = "Texture filtering requires Metal via MoltenVK.";
    graphicsTab.Rows.push_back(std::move(filter));
    auto shaders = PreferenceToggle("ShaderCache", "Remember compiled shaders", true);
    shaders.Available = [self] { return !self.live && !Preference("SoftwareRenderer", 0); };
    shaders.UnavailableReason = "Available from startup Settings with Metal via MoltenVK selected.";
    graphicsTab.Rows.push_back(std::move(shaders));
    graphicsTab.Rows.push_back(heading("Custom textures"));
    auto customTextures = PreferenceToggle("CustomTextures", "Use custom textures", DefaultCustomTextures());
#if TARGET_OS_TV
    customTextures.Available = [] { return !EuropeanPreview && DefaultCustomTextures(); };
    customTextures.UnavailableReason = "This cartridge has no optional texture pack installed.";
    customTextures.Help = self.live ? "Save and reopen ReMasked to apply the change. The ReMasked HUD stays on."
                                    : "Applies when you start the game. The ReMasked HUD stays on.";
    graphicsTab.Rows.push_back(std::move(customTextures));
    if (self.live) {
        auto activePack = info("Active textures", "");
        activePack.DynamicText = [] {
            const bool active = std::getenv("REMASKED_TV_TEXTURE_ROOT") != nullptr;
            const bool requested = !EuropeanPreview && DefaultCustomTextures()
                && Preference("CustomTextures", DefaultCustomTextures());
            if (active == requested) return active ? "Custom pack enabled" : "ReMasked HUD only";
            return active ? "Custom pack active until relaunch" : "Custom pack enabled on next launch";
        };
        graphicsTab.Rows.push_back(std::move(activePack));
    }
#else
    customTextures.Available = stopped;
    customTextures.UnavailableReason = "Change custom textures from startup Settings.";
    graphicsTab.Rows.push_back(std::move(customTextures));
#endif
    graphicsTab.Rows.push_back(heading("Camera"));
    constexpr int defaultCameraDistance = 100;
    auto cameraDistance = PreferenceRow("CameraDistance", "Camera Distance (x)",
                                        defaultCameraDistance, 50, 300, settingsChanged, multiplier);
    cameraDistance.DefaultValue = defaultCameraDistance;
    graphicsTab.Rows.push_back(std::move(cameraDistance));
#if !TARGET_OS_TV
    graphicsTab.Rows.push_back(heading("Casting"));
    auto airPlay = PreferenceRow("AirPlayMode", "Cast layout", int(AirPlayMode::SingleScreen),
                                 int(AirPlayMode::SingleScreen), int(AirPlayMode::TopScreen),
                                 [self] { [self updateAirPlay]; });
    airPlay.Kind = Menu::RowKind::Choice;
    airPlay.Choices = {"AirPlay single screen gameplay", "AirPlay top screen"};
    airPlay.Help = "Connect from Screen Mirroring in Control Center. Single screen uses the iPhone as a touch controller. Top screen puts the touchable 3DS bottom screen between the iPhone’s controls.";
    graphicsTab.Rows.push_back(std::move(airPlay));
#endif

    audioTab.Rows.push_back(heading("Audio"));
    auto volume = PreferenceRow("Volume", "Volume", 100, 0, 100, [] {
        audioPlayer.volume = Preference("Volume", 100) / 100.f;
    }, percent);
    volume.Step = 5;
    volume.Available = [] { return !Preference("Muted", 0); };
    volume.UnavailableReason = "Turn Mute off first.";
    audioTab.Rows.push_back(std::move(volume));
    audioTab.Rows.push_back(PreferenceToggle("Muted", "Mute", false, [] {
        audioPlayer.volume = Preference("Muted", 0) ? 0.f : Preference("Volume", 100) / 100.f;
    }));
    audioTab.Rows.push_back(PreferenceToggle("MuteWhenUnfocused", "Mute when unfocused", false));
    audioTab.Rows.push_back(PreferenceToggle("MuteMusic", "Mute music", false, settingsChanged));

    hudTab.Rows.push_back(heading("Overall HUD"));
    hudTab.Rows.push_back(PreferenceRow("HudSize", "Overall HUD scale", 0, -10, 10, settingsChanged,
                                       [percent](int value) { return percent(100 + value * 5); }));
    hudTab.Rows.push_back(PreferenceRow("HudOpacity", "Overall HUD opacity", 100, 0, 100, settingsChanged, percent));
    using namespace MM3D::HudAdjustments;
    constexpr Part parts[]{Dpad, Magic, Hearts, Buttons, Clock, Rupees, Minigame, Carrots, Timer};
    const auto hudPercent = [percent](int value) { return percent(100 + value * 5); };
    const auto pixels = [](int value) { return std::to_string(value) + " px"; };
    hudTab.Rows.push_back(PreferenceRow("HudHeartSpacing", "Heart spacing", 0,
                                         -HeartSpacingLimit, HeartSpacingLimit, settingsChanged));
    hudTab.Rows.push_back(PreferenceRow("HudMagicHeight", "Magic meter height", 0, -10, 10,
                                         settingsChanged, hudPercent));
    for (Part part : parts) {
        hudTab.Rows.push_back(heading(Labels[part]));
        hudTab.Rows.push_back(PreferenceRow(HudPreference(part, "Size"), "Size", 0, -10, 10,
                                             settingsChanged, hudPercent));
        hudTab.Rows.push_back(PreferenceRow(HudPreference(part, "X"), "Horizontal offset", 0, -80, 80,
                                             settingsChanged, pixels));
        hudTab.Rows.push_back(PreferenceRow(HudPreference(part, "Y"), "Vertical offset", 0, -60, 60,
                                             settingsChanged, pixels));
    }
    hudTab.Rows.push_back(action("Reset gameplay HUD", "", [settingsChanged, parts] {
        for (Part part : parts)
            for (const char* property : {"Size", "X", "Y"})
                SavePreference(HudPreference(part, property).c_str(), 0);
        for (const char* key : {"HudSize", "HudMagicHeight", "HudHeartSpacing", "HideItemMenuPrompts"})
            SavePreference(key, 0);
        SavePreference("HudOpacity", 100);
        settingsChanged();
    }));
    hudTab.Rows.push_back(heading("Title screen"));
    auto titleOffset = [](int value) {
        char text[24];
        std::snprintf(text, sizeof(text), "%.2f px", value / 100.f);
        return std::string(text);
    };
    constexpr const char* poseNames[]{"Logo", "Copyright", "Press Start", "Loading icon"};
    for (unsigned i = 0; i < gameSettings.title.size(); ++i) {
        for (unsigned axis = 0; axis < 3; ++axis) {
            const std::string key = "Title." + std::to_string(i) + "." + std::to_string(axis);
            const std::string label = std::string(poseNames[i]) +
                (axis == 0 ? " horizontal offset" : axis == 1 ? " vertical offset" : " size");
            const auto defaults = RemaskedGameSettings{}.title;
            auto row = PreferenceRow(key, label, std::lround(defaults[i][axis] * 100),
                                     axis == 2 ? 10 : -4000, axis == 2 ? 200 : 4000,
                                     settingsChanged, axis == 2 ? std::function<std::string(int)>(percent)
                                                                : std::function<std::string(int)>(titleOffset));
            hudTab.Rows.push_back(std::move(row));
        }
        const auto resetLabel = std::string("Reset ") + poseNames[i];
        hudTab.Rows.push_back(action(resetLabel.c_str(), "", [i, settingsChanged] {
            for (unsigned axis = 0; axis < 3; ++axis) {
                const auto key = "Title." + std::to_string(i) + "." + std::to_string(axis);
                [NSUserDefaults.standardUserDefaults removeObjectForKey:PreferenceKey(key.c_str())];
            }
            settingsChanged();
        }));
    }
    hudTab.Rows.push_back(action("Reset title screen", "", [] {
        for (unsigned pose = 0; pose < RemaskedGameSettings{}.title.size(); ++pose)
            for (unsigned axis = 0; axis < 3; ++axis) {
                const auto key = "Title." + std::to_string(pose) + "." + std::to_string(axis);
                [NSUserDefaults.standardUserDefaults removeObjectForKey:PreferenceKey(key.c_str())];
            }
        LoadGamePreferences();
    }));

    qualityTab.Rows.push_back(heading("Link movement"));
    qualityTab.Rows.push_back(PreferenceRow("WalkingSpeed", "Walk speed (x)", 100, 50, 300, settingsChanged, multiplier));
    qualityTab.Rows.push_back(PreferenceRow("ClimbingSpeed", "Climb speed (x)", 100, 50, 300, settingsChanged, multiplier));
    qualityTab.Rows.push_back(PreferenceRow("SwimmingSpeed", "Swim speed (x)", 100, 50, 300, settingsChanged, multiplier));
    qualityTab.Rows.push_back(action("Reset movement speeds", "", [settingsChanged] {
        for (const char* key : {"WalkingSpeed", "ClimbingSpeed", "SwimmingSpeed"}) SavePreference(key, 100);
        settingsChanged();
    }));
    qualityTab.Rows.push_back(PreferenceToggle("LowHealthBeepOff", "Disable low-heart beeping", false, settingsChanged));
    qualityTab.Rows.push_back(PreferenceToggle("TatlRemindersOff", "Disable Tatl reminders", false, settingsChanged));
    qualityTab.Rows.push_back(heading("Dialogue and combat"));
    auto dialogueSpeed = PreferenceRow("DialogueSpeed", "Dialogue speed", 0, 0, 2, settingsChanged);
    dialogueSpeed.Kind = Menu::RowKind::Choice;
    dialogueSpeed.Choices = {"Normal", "2×", "Instant"};
    dialogueSpeed.Help = "Controls how quickly dialogue text reveals. Normal is stock speed; 2× doubles reveal speed; Instant shows each page immediately.";
    qualityTab.Rows.push_back(std::move(dialogueSpeed));
    auto freezeTemples = PreferenceToggle("StopTimeInDungeons", "Freeze time in temples & boss rooms", false, settingsChanged);
    freezeTemples.Help = "Pauses the 3-day clock inside the four main temples and their boss rooms.";
    qualityTab.Rows.push_back(std::move(freezeTemples));
    auto cycleArrows = PreferenceToggle("CycleArrows", "Cycle arrows with ZL/ZR while aiming", false, settingsChanged);
    cycleArrows.Help = "While aiming the bow, tap ZL (Target) or ZR (Shield) to cycle between Normal, Fire, Ice, and Light arrows without equipping separate arrow slots.";
    qualityTab.Rows.push_back(std::move(cycleArrows));
    qualityTab.Rows.push_back(heading("Movement assists"));
    auto rollDash = PreferenceToggle("RollDash", "Roll dash", false, settingsChanged);
    rollDash.Help = "Hold A through a human roll to keep sprinting at Bunny Hood speed while running.";
    qualityTab.Rows.push_back(std::move(rollDash));
    auto swimBurst = PreferenceToggle("SwimBurst", "Swim burst", false, settingsChanged);
    swimBurst.Help = "Tap B while surface swimming for a short speed burst.";
    qualityTab.Rows.push_back(std::move(swimBurst));
    auto climbHop = PreferenceToggle("ClimbHop", "Climb hop", false, settingsChanged);
    climbHop.Help = "Tap B while climbing ladders or vines for a quick climb burst.";
    qualityTab.Rows.push_back(std::move(climbHop));
    Menu::Tab restoration{"Restoration Fixes", {}};
    restoration.Rows.push_back(PreferenceToggle("BomberApproachOff", "Bombers don't approach automatically", false, settingsChanged));
    restoration.Rows.push_back(PreferenceToggle("SwordActivateOwls", "Activate owl statues with a sword", false, settingsChanged));
    if (!EuropeanPreview) restoration.Rows.push_back(PreferenceToggle("ClassicDoubleTime", "Classic Song of Double Time", false, settingsChanged));
    auto classicSaving = PreferenceToggle("ClassicSaving", "Classic saving", false, settingsChanged);
    classicSaving.Available = stopped;
    classicSaving.UnavailableReason = "Change this from startup Settings.";
    classicSaving.Help = "Use the Song of Time to establish a permanent save. Owl statues then provide a one-use local save.";
    if (!EuropeanPreview) restoration.Rows.push_back(std::move(classicSaving));
    Menu::Tab difficulty{"Difficulty", {}};
    difficulty.Rows.push_back(PreferenceRow("DamageMultiplier", "Damage taken", 1, 1, 16,
        settingsChanged, [](int value) { return std::to_string(value) + "×"; }));
    difficulty.Rows.push_back(PreferenceRow("RedPotionHearts", "Red potion healing", 20, 1, 20, settingsChanged));
    difficulty.Rows.push_back(PreferenceRow("BluePotionHearts", "Blue potion healing", 20, 1, 20, settingsChanged));
    difficulty.Rows.push_back(PreferenceRow("BottledFairyHearts", "Bottled fairy healing", 10, 1, 20, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("WeakerEnhancedDefense", "Weaker enhanced defense", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("HeartDropsOff", "Disable heart drops", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("RupeeDropsOff", "Disable rupee drops", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("FairyDropsOff", "Disable fairy drops", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("MagicDropsOff", "Disable magic drops", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("AmmoPickupsOff", "Disable ammo pickups", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("LoseRupeesOnDeath", "Lose rupees on death", false, settingsChanged));
    auto deathTime = PreferenceToggle("AdvanceTimeOnDeath", "Dying moves time forward 6 hours", false, settingsChanged);
    deathTime.Help = "Ending the world takes priority when both options are on.";
    difficulty.Rows.push_back(std::move(deathTime));
    difficulty.Rows.push_back(PreferenceToggle("FastTime", "Fast time", false, settingsChanged));
    difficulty.Rows.push_back(PreferenceToggle("EndWorldOnDeath", "World ends on death", false, settingsChanged));
    auto doublePrices = PreferenceToggle("DoubleShopPrices", "Increase purchase prices and fees", false, settingsChanged);
    doublePrices.Available = stopped;
    doublePrices.UnavailableReason = "Change this from startup Settings.";
    doublePrices.Help = "Applies when you next start the game.";
    if (!EuropeanPreview) difficulty.Rows.push_back(std::move(doublePrices));
    auto resetDifficulty = action("Reset difficulty", "", [settingsChanged] {
        for (const char* key : {"WeakerEnhancedDefense", "HeartDropsOff", "RupeeDropsOff",
                "FairyDropsOff", "MagicDropsOff", "AmmoPickupsOff", "LoseRupeesOnDeath",
                "EndWorldOnDeath", "AdvanceTimeOnDeath", "FastTime"}) SavePreference(key, 0);
        SavePreference("DoubleShopPrices", 0);
        SavePreference("DamageMultiplier", 1);
        SavePreference("RedPotionHearts", 20);
        SavePreference("BluePotionHearts", 20);
        SavePreference("BottledFairyHearts", 10);
        settingsChanged();
    });
    resetDifficulty.Available = stopped;
    resetDifficulty.UnavailableReason = "Reset difficulty from startup Settings.";
    difficulty.Rows.push_back(std::move(resetDifficulty));

    auto model = action("Import prepared player model",
                        TARGET_OS_TV ? "Import the prepared Link actor transferred from your Mac."
                                     : "Choose a prepared MM3D actor or folder from Files.",
                        [self] { [self choosePreparedModel]; });
    model.Available = stopped;
    model.UnavailableReason = "Change models from startup Settings.";
    modelsTab.Rows.push_back(std::move(model));
    auto originalModel = action("Use original Link", "Deactivate the actor installed through this menu.",
                                [self] { [self restoreOriginalModel]; });
    originalModel.Available = stopped;
    originalModel.UnavailableReason = "Change models from startup Settings.";
    modelsTab.Rows.push_back(std::move(originalModel));
    NSBundle* appBundle = NSBundle.mainBundle;
    NSString* version = [appBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    NSString* build = [appBundle objectForInfoDictionaryKey:@"CFBundleVersion"];
    if (version.length) aboutTab.Rows.push_back(info("Version", version.UTF8String));
    if (build.length) aboutTab.Rows.push_back(info("Build", build.UTF8String));
#if TARGET_OS_TV
    dataTab.Rows.push_back(heading("iCloud saves"));
#if defined(REMASKED_TV_CLOUD_CONTAINER)
    Menu::Row cloud;
    cloud.Key = "Sync saves with iCloud";
    cloud.Kind = Menu::RowKind::Toggle;
    cloud.Help = "Checks for and backs up permanent save slots. iCloud downloads are applied when the game is closed.";
    cloud.Read = [] { return ReMaskedTVCloudEnabled() ? 1 : 0; };
    cloud.Write = [self](int value) {
        ReMaskedTVCloudSetEnabled(value != 0);
        [self updateTVCloud];
        return Menu::WriteResult{};
    };
    dataTab.Rows.push_back(std::move(cloud));
    auto cloudStatus = info("iCloud status", "");
    cloudStatus.DynamicText = [] {
        char value[512]{};
        ReMaskedTVCloudStatus(value, sizeof(value));
        return std::string(value);
    };
    dataTab.Rows.push_back(std::move(cloudStatus));
    auto checkCloud = action("Check iCloud now", "Checks for newer permanent saves.", [self] {
        ReMaskedTVCloudRequest();
        [self updateTVCloud];
    });
    checkCloud.Available = [] { return ReMaskedTVCloudEnabled() && !ReMaskedTVCloudBusy(); };
    checkCloud.UnavailableReason = "Enable iCloud save sync or wait for the current check.";
    dataTab.Rows.push_back(std::move(checkCloud));
    Menu::Row resolve;
    resolve.Key = "Save conflict";
    resolve.Kind = Menu::RowKind::Choice;
    resolve.Help = "Choose which set of saves to keep when progress differs. This applies to all slots for this conflict only.";
    resolve.Choices = {"Use iCloud saves", "Use Apple TV saves"};
    resolve.ChoicePrompt = "Choose saves";
    resolve.Available = [self] { return !self.live && ReMaskedTVCloudConflict(); };
    resolve.UnavailableReason = "Available at startup when the saves differ.";
    resolve.Write = [self](int index) {
        if (self.live || !ReMaskedTVCloudConflict() || (index != 0 && index != 1))
            return Menu::WriteResult{"No save conflict is available to resolve.", true};
        ReMaskedTVCloudResolve(index == 0);
        [self updateTVCloud];
        char message[512]{};
        ReMaskedTVCloudStatus(message, sizeof(message));
        return Menu::WriteResult{message, ReMaskedTVCloudConflict()};
    };
    dataTab.Rows.push_back(std::move(resolve));
#else
    dataTab.Rows.push_back(info("Save storage", "On this Apple TV. iCloud requires a build signed with your own cloud container."));
#endif
#else
    using ReMaskedDrive::Content;
    using ReMaskedDrive::Resolution;
    auto folder = info("Current data folder", "");
    folder.DynamicText = [] {
        return Preference("ICloudDriveEnabled", 1) ? "iCloud Drive / ReMasked Azahar" : "On this iPhone";
    };
    dataTab.Rows.push_back(std::move(folder));
    auto syncStatus = info("Folder sync", "");
    syncStatus.DynamicText = [] {
        return Preference("ICloudDriveEnabled", 1) ? std::string(ReMaskedDrive::Status().UTF8String) : "Using local data";
    };
    if (!EuropeanPreview) dataTab.Rows.push_back(std::move(syncStatus));
    const auto driveReady = [self] { return !self.live && !self.syncingDrive; };
    auto drive = PreferenceToggle("ICloudDriveEnabled", "Use iCloud Drive", true, [self] {
        if (Preference("ICloudDriveEnabled", 1)) [self prepareDriveSaves];
    });
    drive.Help = "ReMasked creates and manages its own folder. Gameplay uses local working copies.";
    drive.Available = driveReady;
    drive.UnavailableReason = "Available from startup Settings.";
    if (!EuropeanPreview) dataTab.Rows.push_back(std::move(drive));
    auto sync = action("Sync data folder now", "Syncs saves, textures and prepared models. ReMasked checks for newer saves when you reopen the app.",
                       [self] { [self syncDrive:Content::AzaharData resolution:Resolution::Ask showResult:YES]; });
    sync.Available = [driveReady] { return driveReady() && Preference("ICloudDriveEnabled", 1); };
    sync.UnavailableReason = "Enable iCloud Drive from startup Settings.";
    if (!EuropeanPreview) dataTab.Rows.push_back(std::move(sync));
#endif
    auto rom = action("Choose ROM",
        TARGET_OS_TV ? "Import a supported decrypted cartridge transferred from your Mac."
                     : "Choose USA Rev 1 or European Rev 1. European setup reads the verified Restoration files from the app’s restoration folder in Files.",
        [self] { [self chooseROM]; });
    rom.Available = stopped;
    rom.UnavailableReason = "Choose the ROM from startup Settings.";
    dataTab.Rows.push_back(std::move(rom));
    dataTab.Rows.push_back(heading("Custom translation pack"));
    auto translationInfo = info("Translation pack", "");
    translationInfo.DynamicText = [self] {
        return MM3D::TranslationPack::ActiveDescription([self translationLoadDir]);
    };
    dataTab.Rows.push_back(std::move(translationInfo));
    auto importTranslation = action("Import translation folder",
        TARGET_OS_TV ? "Import an extracted RomFS translation folder transferred from your Mac as TranslationPack."
                     : "Choose an extracted RomFS translation folder (containing romfs/ or message/). Preserves ReMasked’s HUD layouts.",
        [self] { [self chooseTranslationPack]; });
    importTranslation.Available = stopped;
    importTranslation.UnavailableReason = "Import a translation pack from startup Settings.";
    dataTab.Rows.push_back(std::move(importTranslation));
    auto removeTranslation = action("Remove translation pack",
        "Removes the installed custom translation pack and restores the cartridge’s original text.",
        [self] { [self removeTranslationPack]; });
    removeTranslation.Available = [self, stopped] {
        return stopped() && MM3D::TranslationPack::HasActiveFiles([self translationLoadDir]);
    };
    removeTranslation.UnavailableReason = "Available from startup Settings when a translation pack is installed.";
    dataTab.Rows.push_back(std::move(removeTranslation));
#if !TARGET_OS_TV
    auto import = action("Import saves", "Select save0.bin, save1.bin or save2.bin.", [self] { [self importSaves]; });
    import.Available = stopped;
    import.UnavailableReason = "Import saves from startup Settings.";
    dataTab.Rows.insert(dataTab.Rows.begin(), std::move(import));
    auto exportSaves = action("Export saves",
        TARGET_OS_TV ? "Prepare save slots for transfer to your Mac." : "Copy save slots to a folder in Files.",
        [self] { [self exportSaves]; });
    exportSaves.Available = stopped;
    exportSaves.UnavailableReason = "Export saves from startup Settings.";
    dataTab.Rows.insert(dataTab.Rows.begin() + 1, std::move(exportSaves));
#endif
    Menu::Row icons;
    icons.Kind = Menu::RowKind::Choice;
    icons.Key = "App icon";
    icons.Choices = {"Combined", "Icon 1", "Icon 2", "Icon 3", "Icon 4"};
    for (int i = 0; i < int(icons.Choices.size()); ++i)
        icons.ChoiceImages.push_back("ReMaskedIcon" + std::to_string(i) + ".png");
    icons.Read = [] {
        NSString* name = UIApplication.sharedApplication.alternateIconName;
        for (int index = 1; index <= 4; ++index)
            if ([name isEqualToString:[NSString stringWithFormat:@"AppIcon%d", index]]) return index;
        return 0;
    };
    icons.Available = [] { return bool(UIApplication.sharedApplication.supportsAlternateIcons); };
    icons.UnavailableReason = "App icon changes are unavailable on this device.";
    icons.Write = [self](int index) {
        UIApplication* app = UIApplication.sharedApplication;
        NSString* name = index ? [NSString stringWithFormat:@"AppIcon%d",index] : nil;
        if ((name == nil && app.alternateIconName == nil) || [name isEqualToString:app.alternateIconName])
            return Menu::WriteResult{};
        [app setAlternateIconName:name completionHandler:^(NSError* error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                UIViewController* presented = self.presentedViewController;
                if (![presented isKindOfClass:ReMaskedSettingsPanel.class]) return;
                [(ReMaskedSettingsPanel*)presented refreshSettings];
                if (error) {
                    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"App Icon"
                        message:error.localizedDescription preferredStyle:UIAlertControllerStyleAlert];
                    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
                    [presented presentViewController:alert animated:YES completion:nil];
                }
            });
        }];
        return Menu::WriteResult{};
    };
    generalTab.Rows.push_back(std::move(icons));
    generalTab.Rows.push_back(heading("Language"));
    auto language = PreferenceRow("GameLanguage", "Game language", 0, 0, int(GameLanguageCount()) - 1);
    language.Kind = Menu::RowKind::Choice;
    language.Choices.assign(GameLanguages.begin(), GameLanguages.begin() + GameLanguageCount());
    language.Read = GameLanguageChoice;
    language.Write = [](int index) {
        SavePreference("GameLanguage", GameLanguagePreferences.at(index));
        return Menu::WriteResult{};
    };
    language.Help = "Applies at the next game launch.";
    language.Available = stopped;
    language.UnavailableReason = "Change the game language from startup Settings.";
    generalTab.Rows.push_back(std::move(language));
    namespace Cheats = MM3D::SimpleCheats;
    Menu::Tab cheatsTab{"Cheats", {}};
    const auto cheatState = [] {
        std::array<int, 4> state{};
        remasked_get_cheats(state.data());
        return state;
    };
    const auto cheatAvailable = [self, cheatState] { return self.live && cheatState()[0] != 0; };
    auto cheatStatus = info("Cheat status", "");
    cheatStatus.DynamicText = [cheatAvailable, cheatState] {
        if (!cheatAvailable()) return "Load a supported save to use cheats.";
        const auto state = cheatState();
        if (state[2]) return "Cheat queued. Resume the game to apply.";
        if (state[3] > 0) return "Cheat applied.";
        if (state[3] < 0) return "Cheat could not be applied.";
        return "One-time cheats apply when you resume. Inventory changes can be saved with the game.";
    };
    cheatsTab.Rows.push_back(std::move(cheatStatus));
    cheatsTab.Rows.push_back(heading("One-time cheats"));
    for (unsigned i = 0; i < Cheats::Count; ++i) {
        Menu::Row row;
        row.Kind = Menu::RowKind::Action;
        row.Key = Cheats::Labels[i];
        row.Help = Cheats::Help[i];
        row.Activate = [i] {
            return remasked_queue_cheat(i) ? Menu::WriteResult{} :
                Menu::WriteResult{"Load a supported save to use this cheat.", true};
        };
        row.Available = cheatAvailable;
        row.UnavailableReason = "Load a supported save to use this cheat.";
        cheatsTab.Rows.push_back(std::move(row));
    }
    cheatsTab.Rows.push_back(heading("Infinite resources"));
    for (unsigned i = 0; i < Cheats::Ammunition.size() + 2; ++i) {
        Menu::Row row;
        const int bit = 1 << i;
        const auto enabled = [cheatState, bit] { return (cheatState()[1] & bit) != 0; };
        row.Kind = Menu::RowKind::Toggle;
        row.Key = i < Cheats::Ammunition.size() ? Cheats::Ammunition[i].label :
            i == Cheats::Ammunition.size() ? "Infinite health" : "Infinite magic";
        row.Help = "Active for this game session.";
        row.Available = [cheatAvailable, enabled] { return cheatAvailable() || enabled(); };
        row.UnavailableReason = "Load a supported save to use this cheat.";
        row.Read = enabled;
        row.Write = [i](int on) {
            return remasked_set_continuous_cheat(i, on != 0) ? Menu::WriteResult{} :
                Menu::WriteResult{"Load a supported save to use this cheat.", true};
        };
        cheatsTab.Rows.push_back(std::move(row));
    }
    cheatsTab.Rows.push_back(action("Turn off all infinite cheats", "", [] {
        remasked_set_continuous_cheat(-1, false);
    }));
    auto group = [&](const char* title, std::initializer_list<Menu::Tab*> sections) {
        Menu::Tab combined{title, {}};
        for (auto* section : sections) {
            if (section->Rows.empty()) continue;
            if (section->Title != title) combined.Rows.push_back(heading(section->Title.c_str()));
            for (auto& row : section->Rows) combined.Rows.push_back(std::move(row));
        }
        document.Tabs.push_back(std::move(combined));
    };
    generalTab.Rows.push_back(heading("Accessibility"));
    generalTab.Rows.push_back(PreferenceToggle("HighContrast", "High-contrast Settings", false, []{}));
    generalTab.Rows.push_back(PreferenceToggle("LowHealthBeepOff", "Disable low-heart beeping", false, settingsChanged));
    generalTab.Rows.push_back(PreferenceToggle("TatlRemindersOff", "Disable Tatl reminders", false, settingsChanged));
    group("General", {&generalTab, &dataTab, &aboutTab});
    group("Graphics", {&graphicsTab, &hudTab});
    group("Audio", {&audioTab});
#if TARGET_OS_TV
    group("Controls", {&controlsTab});
#else
    group("Controls", {&controlsTab, &touchTab});
#endif
    group("Gameplay", {&restoration, &qualityTab, &difficulty});
    group("Mods", {&modelsTab});
    Menu::Tab editor{"Editor", {}}, progress{"Progress", {}};
    if (!EuropeanPreview) {
#if TARGET_OS_TV
        if (!self.live
#if defined(REMASKED_TV_CLOUD_CONTAINER)
            && !ReMaskedTVCloudBusy() && !ReMaskedTVCloudConflict()
#endif
        ) [self restoreLocalSaves];
#endif
        auto session=std::make_shared<AppleSave::Session>(self.saveDirectory,self.live);
        auto idle=[self]{
#if TARGET_OS_TV && defined(REMASKED_TV_CLOUD_CONTAINER)
            if (ReMaskedTVCloudBusy() || ReMaskedTVCloudConflict()) return false;
#endif
            return !self.live && !self.syncingDrive;
        };
        AppleSave::populate(editor,progress,session,[self,session,idle]{
            NSString* file=[NSString stringWithFormat:@"File %d",session->slot+1];
            UIAlertController* dialog=[UIAlertController alertControllerWithTitle:
                [NSString stringWithFormat:@"Overwrite %@ with these edits?",file]
                message:@"Changing quest items or dungeon progress can affect story events." preferredStyle:UIAlertControllerStyleAlert];
            UIAlertAction* cancel=[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil];
            [dialog addAction:cancel];
            [dialog addAction:[UIAlertAction actionWithTitle:[@"Overwrite " stringByAppendingString:file]
                style:UIAlertActionStyleDestructive handler:^(UIAlertAction*){
                    if (!idle() || !session->commit()) {
                        [self settingsNotice:@"The file changed or is unavailable. Reopen the Editor before applying changes."];
                    } else {
#if TARGET_OS_TV
                        [self backUpLocalSaves];
#else
                        if (Preference("ICloudDriveEnabled",1)) [self syncDrive:ReMaskedDrive::Content::AzaharSaves resolution:ReMaskedDrive::Resolution::Ask showResult:NO];
#endif
                    }
                    [(ReMaskedSettingsPanel*)self.presentedViewController refreshSettings];
                }]];
            dialog.preferredAction=cancel;
            [self.presentedViewController presentViewController:dialog animated:YES completion:nil];
        },idle,[self,session](AppleSave::TextPrompt prompt){
            NSString* title=[NSString stringWithUTF8String:prompt.title.c_str()];
            NSString* hint=[NSString stringWithUTF8String:prompt.hint.c_str()];
            NSString* current=[NSString stringWithUTF8String:prompt.current.c_str()];
            const bool digitsOnly=prompt.digits_only;
            UIAlertController* dialog=[UIAlertController alertControllerWithTitle:title
                message:hint preferredStyle:UIAlertControllerStyleAlert];
            [dialog addTextFieldWithConfigurationHandler:^(UITextField* field) {
                field.text=current;
                field.autocorrectionType=UITextAutocorrectionTypeNo;
                field.keyboardType=digitsOnly ? UIKeyboardTypeNumberPad : UIKeyboardTypeDefault;
                field.clearButtonMode=UITextFieldViewModeWhileEditing;
            }];
            [dialog addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
            NSString* okTitle=session->live ? @"Apply" : @"Done";
            __weak UIAlertController* weakDialog=dialog;
            [dialog addAction:[UIAlertAction actionWithTitle:okTitle style:UIAlertActionStyleDefault
                handler:^(UIAlertAction*){
                    NSString* entered=weakDialog.textFields.firstObject.text ?: @"";
                    const std::string next=entered.UTF8String ?: "";
                    if (!prompt.validate(next)) {
                        [self settingsNotice:hint];
                    } else {
                        const auto result=prompt.commit(next);
                        if (result.Error)
                            [self settingsNotice:[NSString stringWithUTF8String:result.Message.c_str()]];
                    }
                    [(ReMaskedSettingsPanel*)self.presentedViewController refreshSettings];
                }]];
            [self.presentedViewController presentViewController:dialog animated:YES completion:nil];
        });
        for(auto& row:editor.Rows) if(row.Key=="Stats & meters")
            row.DynamicText=[session] {
                return std::string(session->live?"Editing active File ":"Editing File ")+std::to_string(session->slot+1)+(session->live?". Save in game to keep edits.":". Apply changes under Save file.");
            };
    } else {
        for(auto* tab:{&editor,&progress}) tab->Rows.push_back(info("Save format","The editor and tracker currently support USA Rev 1."));
    }
    Menu::Tab editorGroups{"Editor",{}};
    editorGroups.Rows.push_back(heading("Live cheats"));
    auto cheatGroup=action("Gameplay cheats","",[]{});
    cheatGroup.Children=std::move(cheatsTab.Rows);
    editorGroups.Rows.push_back(std::move(cheatGroup));
    editorGroups.Rows.push_back(heading("Save editor"));
    Menu::Row* section=nullptr;
    const char* warning=self.live ?
        "Edits take effect immediately. Save in game to keep them, or quit without saving to discard them. Changing quest items or dungeon progress can affect story events." :
        "Applying changes overwrites the selected save file. Changing quest items or dungeon progress can affect story events.";
    for(auto& row:editor.Rows) {
        bool temple=std::find_if(std::begin(AppleSave::temples),std::end(AppleSave::temples),[&](auto name){return row.Key==name;})!=std::end(AppleSave::temples);
        if(row.Kind==Menu::RowKind::Heading && !temple) {
            if(row.Key=="Warp & position") editorGroups.Rows.push_back(heading("Utilities"));
            auto parent=action(row.Key.c_str(),"",[]{});
            parent.DynamicText=std::move(row.DynamicText);
            parent.Children.push_back(info(warning,""));
            editorGroups.Rows.push_back(std::move(parent));section=&editorGroups.Rows.back();
        } else if(section) section->Children.push_back(std::move(row));
        else editorGroups.Rows.push_back(std::move(row));
    }
    group("Editor",{&editorGroups});
    group("Progress", {&progress});
    return document;
}

- (void)mark {
    NSLog(@"REMASKED_AZAHAR_MARK frames=%lu hitches=%lu maxMs=%.1f",(unsigned long)self.frames,(unsigned long)self.hitches,self.worst);
    self.frames = self.hitches = 0; self.worst = 0;
}
- (void)mtkView:(MTKView*)view drawableSizeWillChange:(CGSize)size {
    if (view == airPlayScreen) [self updateTouchPicture];
}
- (void)drawInMTKView:(MTKView*)view {
    if (!self.live || UIApplication.sharedApplication.applicationState != UIApplicationStateActive) { self.last = 0; return; }
    const double now = CACurrentMediaTime();
    GCController* controller = gameplayController();
    GCExtendedGamepad* pad = controller.extendedGamepad;
#if TARGET_OS_TV
    // While playing, send controller presses only to the gamepad profile.
    // UIKit can otherwise also handle B as the system Back button.
    if (self.controllerUserInteractionEnabled != (pad == nil))
        self.controllerUserInteractionEnabled = pad == nil;
#endif
    const bool settingsDown = sampleFrameInput(controller, pad);
    const bool openSettings = settingsDown && !self.settingsButtonHeld;
    self.settingsButtonHeld = settingsDown;
    if (openSettings) { [self openSettings]; return; }
    const double inputEnd = CACurrentMediaTime();
    const double gap = self.last ? (now-self.last)*1000 : 0;
    self.last = now;
    self.frames++;
    if (gap > 50) self.hitches++;
    self.worst = std::max(self.worst,gap);
    // Keep the core at 60 ticks even when presenting 30 frames. The previous
    // tick gives Vulkan a display interval to finish rendering. Present before
    // the next core tick can reuse the same image, keeping both GPU waits.
#if TARGET_OS_TV
    const bool limitPresentation = self.thirtyFPS;
    const bool presentPreviousFrame = limitPresentation && self.frames > 1;
#else
    constexpr bool limitPresentation = false;
    constexpr bool presentPreviousFrame = false;
#endif
    const bool present = !limitPresentation || self.frames % 2 == 1;
    const bool capture = captureFrameTiming();
    RetroVideo::PresentTiming presentTiming;
    double videoMs = 0;
    const auto presentFrame = [&] {
        const double started = CACurrentMediaTime();
        if (video.present(view, airPlayScreen, airPlayDual, capture ? &presentTiming : nullptr,
                          presentPreviousFrame))
            [self updateTouchPicture];
        videoMs = (CACurrentMediaTime()-started)*1000;
    };
    if (present && presentPreviousFrame) presentFrame();
    const double startRun = CACurrentMediaTime();
    retro_run();
    const double endRun = CACurrentMediaTime();
    double backupMs = 0;
#if TARGET_OS_TV
    static double nextLocalBackup = 0;
    if (now >= nextLocalBackup) {
        nextLocalBackup = now + 2;
        [self backUpLocalSaves];
        backupMs = (CACurrentMediaTime()-endRun)*1000;
    }
#endif
    if (self.frames == 1) NSLog(@"REMASKED_AZAHAR_FIRST_TICK");
    if (present && !presentPreviousFrame) presentFrame();
    const double inputMs = (inputEnd-now)*1000, coreMs = (endRun-startRun)*1000;
    if (gap >= 100 || coreMs >= 100 || videoMs >= 100 || backupMs >= 100)
        NSLog(@"REMASKED_AZAHAR_HITCH frame=%lu gapMs=%.1f inputMs=%.1f coreMs=%.1f videoMs=%.1f backupMs=%.1f",
              (unsigned long)self.frames,gap,inputMs,coreMs,videoMs,backupMs);

    if (capture) {
        static unsigned frames, slowFrames, presentedFrames;
        static double totalGap, totalInput, totalCore, totalVideo, maxBackup;
        static RetroVideo::PresentTiming totalWait;
        static bool hadController, hadAirPlay, hadDual, wasLimited;
        const bool connected = pad != nil, external = airPlayScreen != nil;
        if (connected != hadController || external != hadAirPlay || airPlayDual != hadDual ||
            limitPresentation != wasLimited) {
            NSLog(@"REMASKED_FRAME_MODE controller=%d airPlay=%d dual=%d", connected, external, airPlayDual);
            hadController = connected; hadAirPlay = external; hadDual = airPlayDual;
            wasLimited = limitPresentation;
            frames = slowFrames = presentedFrames = 0;
            totalGap = totalInput = totalCore = totalVideo = maxBackup = 0;
            totalWait = {};
            capturedAudioFrames.exchange(0, std::memory_order_relaxed);
        }
        if (gap > 0) {
            totalGap += gap; totalInput += inputMs; totalCore += coreMs; totalVideo += videoMs;
            maxBackup = std::max(maxBackup, backupMs);
            totalWait.vulkanWaitMs += presentTiming.vulkanWaitMs;
            totalWait.drawableWaitMs += presentTiming.drawableWaitMs;
            totalWait.metalWaitMs += presentTiming.metalWaitMs;
            presentedFrames += present;
            slowFrames += gap > 33.4;
            if (++frames == 120) {
                const auto audioFrames = capturedAudioFrames.exchange(0, std::memory_order_relaxed);
                NSLog(@"REMASKED_FRAME_TIMING controller=%d airPlay=%d dual=%d fps=%.1f presentHz=%.1f slow=%u inputMs=%.2f coreMs=%.2f videoMs=%.2f backupMaxMs=%.2f audioFramesPerSecond=%.0f vkWaitMs=%.2f drawableMs=%.2f metalWaitMs=%.2f",
                      connected, external, airPlayDual, 1000*frames/totalGap, 1000*presentedFrames/totalGap, slowFrames,
                      totalInput/frames,totalCore/frames,totalVideo/frames,maxBackup,1000.0*audioFrames/totalGap,
                      totalWait.vulkanWaitMs/frames,totalWait.drawableWaitMs/frames,totalWait.metalWaitMs/frames);
                totalWait = {};
                frames = slowFrames = presentedFrames = 0;
                totalGap = totalInput = totalCore = totalVideo = maxBackup = 0;
            }
        }
    }
}
@end

@interface ReMaskedAirPlayScene : UIResponder <UIWindowSceneDelegate>
@property(nonatomic,strong) UIWindow* window;
@property(nonatomic,strong) MTKView* videoView;
@end

@implementation ReMaskedAirPlayScene
- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session
      options:(UISceneConnectionOptions*)options {
    if (![scene isKindOfClass:UIWindowScene.class]) return;
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene*)scene];
    UIViewController* controller = [UIViewController new];
    self.videoView = [[MTKView alloc] initWithFrame:self.window.bounds device:MTLCreateSystemDefaultDevice()];
    self.videoView.paused = YES;
    self.videoView.framebufferOnly = YES;
    self.videoView.clearColor = MTLClearColorMake(0,0,0,1);
    self.videoView.backgroundColor = UIColor.blackColor;
    controller.view = self.videoView;
    self.window.rootViewController = controller;
    self.window.hidden = NO;
    airPlayScreen = self.videoView;
    [airPlayHost updateAirPlay];
}
- (void)sceneDidDisconnect:(UIScene*)scene {
    if (airPlayScreen == self.videoView) {
        airPlayScreen = nil;
        [airPlayHost updateAirPlay];
    }
    self.window = nil;
    self.videoView = nil;
}
@end

@interface ReMaskedScene : UIResponder <UIWindowSceneDelegate>
@property(nonatomic,strong) UIWindow* window;
@property(nonatomic,strong) id airPlayRegistration;
@property(nonatomic) BOOL returningFromBackground;
@end
@implementation ReMaskedScene
- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session
      options:(UISceneConnectionOptions*)options {
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene*)scene];
    ReMaskedPrototype* host = [ReMaskedPrototype new];
    self.window.rootViewController = host;
    [self.window makeKeyAndVisible];
    airPlayHost = host;
    if (@available(iOS 27.0, *)) {
        // The same public iOS 27 API is available at runtime when built with an older SDK.
        Class accessoryClass = NSClassFromString(@"UISceneAccessory");
        SEL makeAccessory = NSSelectorFromString(@"externalNonInteractiveSceneAccessoryWithConfiguration:");
        SEL registerAccessory = NSSelectorFromString(@"registerSceneAccessory:");
        if ([accessoryClass respondsToSelector:makeAccessory] && [host respondsToSelector:registerAccessory]) {
            UISceneConfiguration* configuration = [[UISceneConfiguration alloc]
                initWithName:@"ReMasked AirPlay" sessionRole:UIWindowSceneSessionRoleExternalDisplayNonInteractive];
            configuration.delegateClass = ReMaskedAirPlayScene.class;
            auto sendObject = reinterpret_cast<id (*)(id, SEL, id)>(objc_msgSend);
            id accessory = sendObject(accessoryClass, makeAccessory, configuration);
            if (accessory)
                self.airPlayRegistration = sendObject(host, registerAccessory, accessory);
        }
    }
    [host updateAirPlay];
    [host prepareDriveSaves];
    NSLog(@"REMASKED_AZAHAR_LAUNCHER");
    if (getenv("REMASKED_AZAHAR_SMOKE")) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            [host startGame];
        });
    }
}
- (void)sceneDidEnterBackground:(UIScene*)scene {
    self.returningFromBackground = YES;
    [(ReMaskedPrototype*)self.window.rootViewController backUpDriveSaves];
}
- (void)sceneWillResignActive:(UIScene*)scene {
    ReMaskedPrototype* host = (ReMaskedPrototype*)self.window.rootViewController;
    [host.bottomTouchView cancelTouch];
    ReMaskedAzaharReleaseTouch();
    UIApplication.sharedApplication.idleTimerDisabled = NO;
    if (airPlayScreen || Preference("MuteWhenUnfocused", 0)) [audioPlayer stop];
}
- (void)sceneDidBecomeActive:(UIScene*)scene {
    ReMaskedPrototype* host = (ReMaskedPrototype*)self.window.rootViewController;
    [host updateAirPlayIdleTimer];
    if (host.live && !audioPlayer.playing) [audioPlayer play];
    if (self.returningFromBackground || host.foregroundSaveCheckPending) {
        self.returningFromBackground = NO;
        [host refreshSavesAfterForeground];
    }
}
@end
@interface ReMaskedApp : UIResponder <UIApplicationDelegate>
@end
@implementation ReMaskedApp
@end
int main(int argc, char* argv[]) {
    @autoreleasepool { return UIApplicationMain(argc,argv,nil,NSStringFromClass(ReMaskedApp.class)); }
}

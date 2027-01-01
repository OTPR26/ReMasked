#include "mm3d/android_menu.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef ENABLE_MM3D_GAME_FOLDER
#include "mm3d/desktop_motion.h"
#endif
#include <array>
#include <algorithm>
#include <functional>
#include <stdexcept>
#include <QApplication>
#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QPointer>
#include <QDialogButtonBox>
#include <QDir>
#include <QDesktopServices>
#include <QUrl>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QIcon>
#include <QButtonGroup>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QScrollBar>
#include <QShortcut>
#include <QStandardPaths>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include "citra_qt/dekui_frontend.h"
#include "citra_qt/dekui_save_panels.h"
#include "mm3d/simple_cheats.h"
#include "mm3d/controller_autoconfig.h"
#include "mm3d/overlay.h"
#include "citra_qt/launcher_icon.h"
#include "citra_qt/dekui_import.h"
#ifdef Q_OS_MACOS
#include "citra_qt/dekui_icloud.h"
#endif
#ifdef ENABLE_MM3D_GAME_FOLDER
#include "mm3d/high_refresh.h"
#include <QCryptographicHash>
#include <QEventLoop>
#ifndef Q_OS_LINUX
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#endif
#endif
#include "common/param_package.h"
#include "common/scm_rev.h"
#include "common/settings.h"
#include "core/frontend/input.h"
#include "input_common/main.h"
#include "mm3d/camera_distance.h"
#include "mm3d/diagnostics.h"
#include "mm3d/game_folder.h"
#include "mm3d/game_setup.h"
#include "mm3d/player_settings.h"
#include "mm3d/pictograph.h"

namespace MM3D::DesktopFrontend {
namespace {
class IconChoice final : public QPushButton {
public:
    IconChoice() {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setMinimumWidth(32);
        setFixedHeight(86);
    }
protected:
    void resizeEvent(QResizeEvent* event) override {
        QPushButton::resizeEvent(event);
        const int side=std::clamp(width()-12, 16, 72);
        setIconSize(QSize(side,side));
    }
};

class SettingsTab final : public QPushButton {
public:
    using QPushButton::QPushButton;
protected:
    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        if (!property("active").toBool()) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(DesktopRows::highContrast(this) ? QColor(Qt::white) : QColor("#b97df2"));
        painter.drawRoundedRect(QRectF(8, height()-4, width()-16, 4), 2, 2);
    }
};

// Section captions share the sidebar with selectable cards but have their own metrics.
class SectionDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static constexpr int HeadingRole = Qt::UserRole + 1;
    static constexpr int ValueRole = Qt::UserRole + 2;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.data(HeadingRole).toBool())
            return {0, 32};
        return QStyledItemDelegate::sizeHint(option, index);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        if (!index.data(HeadingRole).toBool()) {
            const QString value=index.data(ValueRole).toString();
            QStyledItemDelegate::paint(painter, option, index);
            if (option.state & QStyle::State_Selected) {
                painter->save();
                painter->setRenderHint(QPainter::Antialiasing);
                painter->setPen(Qt::NoPen);
                painter->setBrush(QColor("#c998ff"));
                painter->drawRoundedRect(option.rect.x()+5,
                    option.rect.y()+8, 4, std::max(4, option.rect.height()-24), 2, 2);
                painter->restore();
            }
            if (!value.isEmpty()) {
                painter->save();
                painter->setPen(option.state & QStyle::State_Selected ? QColor("#c998ff") : QColor("#b0a4c4"));
                painter->drawText(option.rect.adjusted(12,0,-16,-8), Qt::AlignRight|Qt::AlignVCenter, value);
                painter->restore();
            }
            return;
        }
        painter->save();
        QFont font = option.font;
        font.setPixelSize(12);
        font.setBold(true);
        painter->setFont(font);
        const bool contrast = option.widget && option.widget->property("highContrast").toBool();
        painter->setPen(contrast ? QColor(Qt::white) : QColor(180, 146, 220, 214));
        painter->drawText(option.rect.adjusted(4, 0, -4, -5),
                          Qt::AlignLeft | Qt::AlignBottom, index.data().toString());
        painter->restore();
    }
};

const char* Theme = R"(
QDialog,QWidget#Startup{background:#08070d;color:#f2eff8;font-family:'Fira Sans','Liberation Sans';font-size:17px;}
QLabel{color:#e6dff0;background:transparent;}
QToolButton{background:#1b142b;color:#dab8ff;border:1px solid #513969;border-radius:8px;padding:3px 8px;} QToolButton:focus{border:2px solid #dab8ff;}
QSlider:horizontal{min-height:18px;}
QSlider::groove:horizontal{height:4px;background:#342642;border-radius:2px;}
QSlider::sub-page:horizontal{background:#b97df2;border-radius:2px;}
QSlider::handle:horizontal{background:#c998ff;border:1px solid #dab8ff;width:14px;margin:-5px 0;border-radius:7px;}
QSlider::handle:horizontal:focus{background:white;border:2px solid #dab8ff;}
QLabel#Heading{color:#f2eff8;font-size:22px;font-weight:700;}
QLabel#DetailHeading{color:#c998ff;font-size:21px;font-weight:700;}
QLabel#Hint{color:#b0a4c4;font-size:14px;}
QFrame#SettingsContainer{background:#0c0914;border:1px solid rgba(148,108,196,128);border-radius:14px;}
QWidget#TopTabBar{background:#151021;border-bottom:1px solid rgba(148,108,196,120);border-top-left-radius:13px;border-top-right-radius:13px;}
QPushButton#TopTab{background:transparent;color:#b0a4c4;border:0;border-bottom:3px solid transparent;border-radius:0;padding:12px 10px;min-height:26px;}
QPushButton#TopTab:hover,QPushButton#TopTab:focus{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 rgba(185,125,242,0),stop:1 rgba(185,125,242,36));color:#f2eff8;border-bottom:3px solid rgba(185,125,242,170);}
QPushButton#TopTab[active="true"]{background:qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 rgba(185,125,242,0),stop:1 rgba(185,125,242,64));color:#ffffff;font-weight:700;border-bottom:3px solid transparent;}
QPushButton,QComboBox,QDoubleSpinBox{color:#f2eff8;background:#151022;border:1px solid rgba(148,108,196,74);border-radius:11px;padding:10px 14px;min-height:24px;}
QPushButton:hover,QPushButton:focus,QComboBox:focus,QDoubleSpinBox:focus{background:#42226b;color:#ffffff;border:2px solid #dab8ff;}
QComboBox QAbstractItemView{background:#171124;color:#f2eff8;alternate-background-color:#171124;selection-background-color:#42226b;selection-color:#ffffff;border:1px solid #946cc4;outline:0;border-radius:10px;}
QComboBox QAbstractItemView::item{background:#171124;color:#f2eff8;padding:8px 12px;min-height:24px;}
QComboBox QAbstractItemView::item:selected{background:#42226b;color:#ffffff;}
QComboBox QAbstractItemView::item:disabled{color:#9b90a6;}
QPushButton:disabled{color:#777;background:#140f1d;border-color:rgba(148,108,196,30);}
QListWidget{background:#0c0914;color:#e6dff0;border:0;border-right:1px solid rgba(148,108,196,115);outline:0;padding:18px 16px;min-width:220px;}
QListWidget::item{padding:13px 16px;border-radius:12px;margin-bottom:8px;background:#151022;border:1px solid rgba(148,108,196,74);color:#e6dff0;}
QListWidget::item:hover{background:#2a1744;border:1px solid rgba(185,125,242,165);}
QListWidget::item:selected{background:#311b50;border:2px solid #b97df2;color:#ffffff;font-weight:700;}
QScrollArea,QWidget#Panel{border:0;background:#110d1b;}
QGroupBox{color:#b492dc;background:#151022;border:1px solid rgba(148,108,196,74);border-radius:12px;margin-top:20px;padding:14px;} QGroupBox::title{subcontrol-origin:margin;left:14px;font-weight:700;}
QCheckBox{color:#f2eff8;background:#151022;border:1px solid rgba(148,108,196,74);border-radius:12px;padding:11px 14px;} QCheckBox:focus,QCheckBox:hover{background:#2a1744;border:1px solid #b97df2;} QCheckBox::indicator{width:22px;height:22px;border-radius:6px;border:1px solid #946cc4;background:#0a0712;} QCheckBox::indicator:checked{background:#8f4ee6;border-color:#dab8ff;}
QScrollBar:vertical{background:transparent;width:10px;margin:4px 2px;} QScrollBar::handle:vertical{background:rgba(148,108,196,150);min-height:44px;border-radius:5px;}
QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}
)";
QString Root() {
    return GameFolder::Root();
}
QJsonObject Read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object()
                                       : QJsonObject{};
}
void Write(const QString& path, const QJsonObject& obj) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(obj).toJson()) < 0 || !f.commit())
        throw std::runtime_error("Could not save settings");
}
QString PrefsPath() {
    return Root() + QStringLiteral("/desktop-settings.json");
}
QString PresentationPath() {
    return Root() + QStringLiteral("/user/config/mm3d-local/presentation.json");
}
QJsonObject Presentation() {
    auto defaults = Read(GameFolder::PackageRoot() +
                         QStringLiteral("/resources/mm3d/defaults/presentation.json"));
    const auto saved = Read(PresentationPath());
    for (auto i = saved.begin(); i != saved.end(); ++i)
        defaults.insert(i.key(), i.value());
    const auto pending = Read(PrefsPath()).value(QStringLiteral("pending_settings")).toObject();
    for (auto i = pending.begin(); i != pending.end(); ++i)
        defaults.insert(i.key(), i.value());
    return defaults;
}
#ifdef ENABLE_MM3D_GAME_FOLDER
QString PrepareHighRefresh() {
    const QString user = Root() + QStringLiteral("/user/");
    QFile restoration(user + QStringLiteral("load/mods/0004000000125500/code.bps"));
    const auto sha = [](const QByteArray& bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    };
    if (RomRegion::EuropeanPreview() || restoration.size() != 602491 || !restoration.open(QIODevice::ReadOnly) ||
        sha(restoration.readAll()) != "0c3b2c6286dcc9a6a6608b4bc567a6cb1a3fa68415a9875012aea0a29ef9312a")
        return QStringLiteral("120 FPS requires the USA Rev 1 ReMasked setup.");
    const QString path = QFileInfo(PresentationPath()).dir().filePath(QStringLiteral("rf-120.ips"));
    const auto valid = [&](const QByteArray& bytes) {
        return bytes.size() == 3184 && sha(bytes) ==
            "71512d1dc4406a36a51727e98eecdce52dcc73d4237c6c4f22355b2303438229";
    };
    QFile cached(path);
    if (cached.size() == 3184 && cached.open(QIODevice::ReadOnly) && valid(cached.readAll()))
        return {};
    const QString url = QStringLiteral("https://raw.githubusercontent.com/rfandango/azahar-rf/"
        "b4888ba34c3a467da1d7a93e68283dd5f1605312/src/android/app/src/main/assets/"
        "bundled_mods/0004000000125500/fps120/code_pr.ips");
    QByteArray bytes;
#ifdef Q_OS_LINUX
    // Avoid loading Qt's OpenSSL 3 plugin into a process that statically links LibreSSL.
    auto fetch = [](const QString& program, const QStringList& args, QByteArray& out, QString& err) -> bool {
        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("LD_LIBRARY_PATH"));
        env.remove(QStringLiteral("LD_PRELOAD"));
        env.remove(QStringLiteral("OPENSSL_CONF"));
        env.remove(QStringLiteral("OPENSSL_MODULES"));
        proc.setProcessEnvironment(env);
        QEventLoop loop;
        QObject::connect(&proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &loop, &QEventLoop::quit);
        QObject::connect(&proc, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
        proc.start(program, args);
        if (!proc.waitForStarted(3000)) {
            err = proc.errorString();
            return false;
        }
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &proc, &QProcess::kill);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(20000);
        if (proc.state() != QProcess::NotRunning)
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            const auto stderr_text = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            err = stderr_text.isEmpty() ? proc.errorString() : stderr_text;
            return false;
        }
        out = proc.readAllStandardOutput();
        return true;
    };
    QString download_error;
    if (!fetch(QStringLiteral("curl"),
               {QStringLiteral("-fsSL"), QStringLiteral("--connect-timeout"), QStringLiteral("10"),
                QStringLiteral("--max-time"), QStringLiteral("15"), url},
               bytes, download_error) &&
        !fetch(QStringLiteral("python3"),
               {QStringLiteral("-c"),
                QStringLiteral("import sys, urllib.request; sys.stdout.buffer.write(urllib.request.urlopen(sys.argv[1], timeout=15).read())"),
                url},
               bytes, download_error)) {
        return QStringLiteral("Could not download the 120 FPS patch. ") + download_error;
    }
#else
    QNetworkAccessManager network;
    QNetworkRequest request{QUrl(url)};
    request.setTransferTimeout(15000);
    auto* reply = network.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (reply->error() != QNetworkReply::NoError)
        return QStringLiteral("Could not download the 120 FPS patch. ") + reply->errorString();
    bytes = reply->readAll();
#endif
    if (!valid(bytes))
        return QStringLiteral("The downloaded 120 FPS patch failed verification.");
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
        return QStringLiteral("Could not save the verified 120 FPS patch.");
    return {};
}
#endif
void SetValues(const QJsonObject& changes) {
    const bool ready = QFileInfo::exists(Root() + QStringLiteral("/user/setup/ready.json"));
    const QString path = ready ? PresentationPath() : PrefsPath();
    auto document = Read(path);
    auto values = ready ? document : document.value(QStringLiteral("pending_settings")).toObject();
    for (auto it = changes.begin(); it != changes.end(); ++it)
        values.insert(it.key(), it.value());
    if (ready)
        document = values;
    else
        document.insert(QStringLiteral("pending_settings"), values);
    Write(path, document);
#ifdef ENABLE_MM3D_PRESENTATION
    if(ready) RequestPresentationSettingsReload();
#endif
}
void Set(const QString& key, const QJsonValue& value) {
    SetValues({{key, value}});
}
void SetPreference(const QString& key, const QString& value) {
    auto obj = Read(PrefsPath());
    obj.insert(key, value);
    Write(PrefsPath(), obj);
    if (key == QStringLiteral("textures"))
        DesktopImport::SyncTextureSource();
}

// The emulator and Settings objects bind their user tree at startup.
bool SelectCartridge(QWidget* parent, const QString& file) {
    if (file.isEmpty()) return false;
    const auto diagnosis = GameFolder::DiagnoseCartridge(file);
    if (!diagnosis.isEmpty()) {
        QMessageBox::warning(parent, QStringLiteral("Choose ROM"), diagnosis);
        return false;
    }
    const auto title = GameFolder::CartridgeTitle(file);
    if (title != RomRegion::USA && title != RomRegion::EUR) {
        QMessageBox::warning(parent, QStringLiteral("Choose ROM"), GameFolder::MissingGameMessage());
        return false;
    }
    const bool european = title == RomRegion::EUR;
    if (european == RomRegion::EuropeanPreview()) {
        SetPreference(QStringLiteral("mm_rom"), file);
        return true;
    }
    try {
        const auto root = GameFolder::RootFor(european);
        if (QFileInfo(root).isSymLink() || QFileInfo(root + QStringLiteral("/user")).isSymLink())
            throw std::runtime_error("The selected region’s data folder is a symbolic link.");
        const auto path = root + QStringLiteral("/desktop-settings.json");
        auto settings = Read(path);
        settings.insert(QStringLiteral("mm_rom"), file);
        Write(path, settings);
        const auto selection = GameFolder::RegionSelection();
        if (!QDir().mkpath(QFileInfo(selection).absolutePath()))
            throw std::runtime_error("Could not open the data folder.");
        auto writeRegion = [&](bool eur) {
            QSaveFile region(selection);
            const QByteArray code = eur ? "EUR" : "USA";
            return region.open(QIODevice::WriteOnly) && region.write(code) == code.size() && region.commit();
        };
        if (!writeRegion(european)) throw std::runtime_error("Could not save the selected region.");
        const auto executable = qEnvironmentVariable("APPIMAGE", QCoreApplication::applicationFilePath());
        if (!QProcess::startDetached(executable, {})) {
            if (!writeRegion(!european))
                throw std::runtime_error("Restart ReMasked to load the selected region.");
            throw std::runtime_error("Could not restart ReMasked.");
        }
        QCoreApplication::quit();
    } catch (const std::exception& error) {
        QMessageBox::warning(parent, QStringLiteral("Choose ROM"), QString::fromUtf8(error.what()));
    }
    return false;
}

int SelectedIcon() {
    return std::clamp(Read(PrefsPath()).value(QStringLiteral("launcher_icon")).toString().toInt(), 0, 4);
}
QString IconResource(int index) {
    return QStringLiteral(":/dekui/icon-%1.png").arg(index);
}
void ApplyIcon() {
    const auto resource = IconResource(SelectedIcon());
    const QIcon icon(resource);
    QApplication::setWindowIcon(icon);
    for (auto* widget : QApplication::topLevelWidgets())
        widget->setWindowIcon(icon);
#ifdef Q_OS_WIN
    const QString iconPath = Root() + QStringLiteral("/user/config/launcher/icon-%1.ico").arg(SelectedIcon());
    if (LauncherIcon::SaveIco(resource, iconPath))
        LauncherIcon::ApplyWindows(iconPath);
#endif
#ifdef Q_OS_LINUX
    // Update the same managed desktop entry; never create another shortcut.
    const QString iconPath = Root() + QStringLiteral("/user/config/launcher/icon-%1.png").arg(SelectedIcon());
    QDir().mkpath(QFileInfo(iconPath).absolutePath());
    QFile artwork(resource);
    if (!artwork.open(QIODevice::ReadOnly))
        return;
    const auto image = artwork.readAll();
    if (image.isEmpty())
        return;
    QFile existing(iconPath);
    const bool current = existing.open(QIODevice::ReadOnly) && existing.readAll() == image;
    existing.close();
    if (!current) {
        QSaveFile iconFile(iconPath);
        if (!iconFile.open(QIODevice::WriteOnly) || iconFile.write(image) != image.size() ||
            !iconFile.commit())
            return;
    }
    const QString applications = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/applications/");
    for (const auto& name : {QStringLiteral("io.github.otpr26.remasked.desktop"), QStringLiteral("majora-remasked.desktop"), QStringLiteral("io.github.tgacquin.dekui.desktop")}) {
        const auto path = applications + name;
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) continue;
        const auto previous = QString::fromUtf8(input.readAll());
        input.close();
        if (!previous.contains(QStringLiteral("X-ReMasked-Managed=true"))) continue;
        auto lines = previous.split(QLatin1Char('\n'));
        for (auto& line : lines)
            if (line.startsWith(QStringLiteral("Icon="))) line = QStringLiteral("Icon=") + iconPath;
        const auto updated = lines.join(QLatin1Char('\n'));
        if (updated != previous) {
            QSaveFile output(path);
            if (output.open(QIODevice::WriteOnly) && output.write(updated.toUtf8()) >= 0)
                output.commit();
        }
    }
#endif
}
QPushButton* Button(QVBoxLayout* box, const QString& text, std::function<void()> callback) {
    const bool setting=box->parentWidget() && box->parentWidget()->objectName()==QStringLiteral("Panel");
    auto* b = setting ? new DesktopRows::Action(text) : new QPushButton(text);
    if(setting) box->addWidget(b);
    else {b->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Preferred);box->addWidget(b,0,Qt::AlignLeft);}
    QObject::connect(b, &QPushButton::clicked, b, std::move(callback));
    return b;
}
void Note(QVBoxLayout* box, const QString& text) {
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color:#b5a9c2;padding:8px;"));
    box->addWidget(label);
}
void Heading(QVBoxLayout* box, const QString& text) {
    auto* label = new QLabel(text);
    label->setObjectName(QStringLiteral("Heading"));
    box->addWidget(label);
}
bool NavigateSettingsPane(QWidget* dialog, QWidget* target, int key);
bool NavigateLauncher(QWidget* target, int key);

// Resolve logical buttons through the saved controller profile.
QPointer<QDialog> embeddedSettings;
class MenuInput final : public QObject {
    QTimer timer;
    QElapsedTimer clock;
    std::array<std::unique_ptr<Input::ButtonDevice>, 10> devices;
    std::array<bool, 10> previous{};
    std::array<qint64, 10> repeat{};
    QString signature;
    QPointer<QWidget> previousSurface;
    bool closeOnRelease = false;

public:
    MenuInput(QWidget* launcher) : QObject(launcher) {
        clock.start();
        connect(&timer, &QTimer::timeout, this, [this, launcher] {
            auto* surface = QApplication::activeModalWidget();
            if (!surface && embeddedSettings && embeddedSettings->isVisible() &&
                QApplication::activeWindow()==embeddedSettings->window())
                surface=embeddedSettings;
            if (!surface && launcher && launcher->isVisible() &&
                QApplication::activeWindow() == launcher->window())
                surface = launcher;
            if (!surface || !surface->isEnabled() || !surface->property("dekuiMenu").toBool())
                return;
            QSettings ini(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
            const int profile = ini.value(QStringLiteral("Controls/profile"), 0).toInt() + 1;
            const QString prefix =
                ini.value(QStringLiteral("Controls/profiles/size"), 0).toInt() > 0
                    ? QStringLiteral("Controls/profiles/%1/").arg(profile)
                    : QStringLiteral("Controls/");
            constexpr int logical[]{Settings::NativeButton::A,     Settings::NativeButton::B,
                                    Settings::NativeButton::Start, Settings::NativeButton::Up,
                                    Settings::NativeButton::Down,  Settings::NativeButton::Left,
                                    Settings::NativeButton::Right, Settings::NativeButton::Select, Settings::NativeButton::L, Settings::NativeButton::R};
            QStringList saved;
            for (int i : logical)
                saved << ini.value(prefix + QString::fromUtf8(Settings::NativeButton::mapping[i]),
                                   QStringLiteral("engine:null"))
                             .toString();
            if(surface->property("saveToolsDialog").toBool() &&
               Common::ParamPackage(saved[2].toStdString()).Get("engine","")=="sdl")
                saved.swapItemsAt(2,7);
            const auto current = saved.join(QLatin1Char('|'));
            if (current != signature || previousSurface != surface) {
                previousSurface = surface;
                closeOnRelease = false;
                signature = current;
                for (int i = 0; i < int(devices.size()); ++i) {
                    auto binding = saved[i].toStdString();
                    if (i >= 8)
                        binding = ControllerAutoConfig::MenuTabBinding(
                            binding, logical[i], InputCommon::GetControllerButtonBinds);
                    devices[i] = Input::CreateDevice<Input::ButtonDevice>(binding);
                }
                previous.fill(true);
            }
            for (int i = 0; i < int(devices.size()); ++i) {
                const bool down = devices[i] && devices[i]->GetStatus();
                const bool trigger =
                    down && (!previous[i] || (i >= 3 && i <= 6 && clock.elapsed() >= repeat[i]));
                if (i == 7 && surface->property("saveToolsDialog").toBool()) {
                    if (trigger) closeOnRelease = true;
                    previous[i] = down;
                    if (!down && closeOnRelease) {
                        closeOnRelease = false;
                        static_cast<QDialog*>(surface)->accept();
                        return;
                    }
                    continue;
                }
                if (trigger) {
                    repeat[i] = clock.elapsed() + (previous[i] ? 110 : 400);
                    if(i>=8) {
                        QKeyEvent tabPress(QEvent::KeyPress,i==8?Qt::Key_PageUp:Qt::Key_PageDown,Qt::NoModifier);
                        QApplication::sendEvent(surface,&tabPress);
                        previous[i]=down;continue;
                    }
                    const int key = i == 0 || i == 2   ? Qt::Key_Return
                                    : i == 1 || i == 7 ? Qt::Key_Escape
                                    : i == 3           ? Qt::Key_Up
                                    : i == 4           ? Qt::Key_Down
                                    : i == 5           ? Qt::Key_Left
                                                       : Qt::Key_Right;
                    auto* target = QApplication::activePopupWidget();
                    if (target) {
                        if (auto* focused = QApplication::focusWidget();
                            focused && (focused == target || target->isAncestorOf(focused))) {
                            target = focused;
                        }
                    } else {
                        target = surface->focusWidget();
                        if (!target)
                            target = surface;
                        if (NavigateLauncher(surface, key) ||
                            NavigateSettingsPane(surface, target, key)) {
                            previous[i] = down;
                            continue;
                        }
                        if (key == Qt::Key_Return) {
                            if (auto* button = qobject_cast<QAbstractButton*>(target)) {
                                QTimer::singleShot(0, button, &QAbstractButton::click);
                                previous[i] = down;
                                continue;
                            }
                            if (auto* choice = qobject_cast<QComboBox*>(target)) {
                                choice->showPopup();
                                previous[i] = down;
                                continue;
                            }
                        }
                        if ((key == Qt::Key_Up || key == Qt::Key_Down) &&
                            qobject_cast<QPushButton*>(target)) {
                            QKeyEvent press(QEvent::KeyPress, Qt::Key_Tab,
                                            key == Qt::Key_Up ? Qt::ShiftModifier
                                                             : Qt::NoModifier);
                            QApplication::sendEvent(target, &press);
                            previous[i] = down;
                            continue;
                        }
                    }
                    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
                    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
                    QApplication::sendEvent(target, &press);
                    QApplication::sendEvent(target, &release);
                }
                previous[i] = down;
            }
        });
        timer.start(30);
    }
};
class SettingsDialog final : public QDialog {
    QListWidget* rail{};
    QScrollArea* scroll{};
    QLabel* detailTitle{};
    QLabel* detailHelp{};
    QVBoxLayout* box{};
    int detailInset = 28;
    enum { EditorTab=5, ProgressTab=6, ModsTab=7, TabCount=8 };
    std::unique_ptr<DesktopSave::Panels> tools;
    QPixmap trackerAtlas;
    std::array<QPushButton*, TabCount> tab_buttons{};
    std::array<QString, TabCount> tab_saved_page{};
    int active_tab = 0;
    bool running;
    QString page = QStringLiteral("General");
    QWidget* number_edit = nullptr;
    void resizeEvent(QResizeEvent* event) override {
        QDialog::resizeEvent(event);
        if(layout()) {
            const int inset=width()<960 ? 22 : 34;
            layout()->setContentsMargins(inset,width()<960?12:20,inset,width()<960?12:20);
        }
    }
    bool eventFilter(QObject* object,QEvent* event) override {
        if(object==parentWidget() && event->type()==QEvent::Resize)
            setGeometry(parentWidget()->rect());
        return QDialog::eventFilter(object,event);
    }
    void keyPressEvent(QKeyEvent* event) override {
        if(NavigatePane(focusWidget(),event->key())) {event->accept();return;}
        QDialog::keyPressEvent(event);
    }

    QStringList PagesForTab(int tab) const {
        switch (tab) {
        case 0: return {QStringLiteral("Appearance"), QStringLiteral("Language"), QStringLiteral("Accessibility"), QStringLiteral("Data"), QStringLiteral("Custom translation pack"), QStringLiteral("About")};
        case 1: return {QStringLiteral("Display"), QStringLiteral("Frame rate"), QStringLiteral("Renderer"), QStringLiteral("Custom textures"), QStringLiteral("Camera"), QStringLiteral("HUD")};
        case 2: return {QStringLiteral("Game audio"), QStringLiteral("Audio emulation")};
        case 3: return {QStringLiteral("Game prompts"), QStringLiteral("Motion / Gyro"), QStringLiteral("Controller bindings"), QStringLiteral("Screen layout")};
        case 4: return {QStringLiteral("Restoration Fixes"), QStringLiteral("Link movement"), QStringLiteral("Difficulty")};
        case ModsTab: return {QStringLiteral("Models"), QStringLiteral("PAK Loader")};
        default: {
            QStringList list;
            if(tab==EditorTab) list<<QStringLiteral("Gameplay cheats");
            if(tools) for(const auto& row:tools->tab(tab==EditorTab).Rows)
                if(row.Kind!=DesktopSave::Menu::RowKind::Heading) list<<DesktopSave::Text(row.Key);
            if(list.isEmpty() || (tab==EditorTab && list.size()==1)) list<<QStringLiteral("Save format");
            return list;
        }
        }
    }
    int TabForPage(const QString& name) {
        for (int t = 0; t < TabCount; ++t) {
            if (PagesForTab(t).contains(name)) return t;
        }
        return 0;
    }
    void SelectTopTab(int tab, const QString& target_page = {}) {
        tab = ((tab % TabCount) + TabCount) % TabCount;
        if (active_tab >= 0 && active_tab < TabCount && !page.isEmpty()) tab_saved_page[active_tab] = page;
        active_tab = tab;
        for (int i = 0; i < TabCount; ++i) {
            if (!tab_buttons[i]) continue;
            tab_buttons[i]->setProperty("active", i == active_tab);
            tab_buttons[i]->style()->unpolish(tab_buttons[i]);
            tab_buttons[i]->style()->polish(tab_buttons[i]);
        }
        const auto items = PagesForTab(active_tab);
        const QString desired = !target_page.isEmpty() && items.contains(target_page)
            ? target_page
            : (!tab_saved_page[active_tab].isEmpty() && items.contains(tab_saved_page[active_tab])
                   ? tab_saved_page[active_tab]
                   : items.first());
        rail->blockSignals(true);
        rail->clear();
        for (const auto& item : items) {
            auto heading=[&](QString name){auto* h=new QListWidgetItem(name.toUpper(),rail);h->setData(SectionDelegate::HeadingRole, true);h->setFlags(Qt::NoItemFlags);};
            static const QMap<QString,QString> sections{
                {QStringLiteral("Appearance"),QStringLiteral("Interface")},
                {QStringLiteral("Data"),QStringLiteral("Data & Saves")},
                {QStringLiteral("About"),QStringLiteral("System")},
                {QStringLiteral("Display"),QStringLiteral("Display & Performance")},
                {QStringLiteral("Custom textures"),QStringLiteral("Visuals")},
                {QStringLiteral("HUD"),QStringLiteral("HUD")},
                {QStringLiteral("Game audio"),QStringLiteral("Output")},
                {QStringLiteral("Game prompts"),QStringLiteral("Controller")},
                {QStringLiteral("Screen layout"),QStringLiteral("Display")},
                {QStringLiteral("Restoration Fixes"),QStringLiteral("Enhancements")},
                {QStringLiteral("Difficulty"),QStringLiteral("Difficulty")},
                {QStringLiteral("Models"),QStringLiteral("Player Models")}};
            if(active_tab!=EditorTab && active_tab!=ProgressTab && sections.contains(item)) heading(sections.value(item));
            if(active_tab==EditorTab && item==items.first()) heading(QStringLiteral("Live cheats"));
            if(active_tab==EditorTab && items.indexOf(item)==1) heading(QStringLiteral("Save editor"));
            if(active_tab==EditorTab && item==QStringLiteral("Warp & position")) heading(QStringLiteral("Utilities"));
            if(active_tab==ProgressTab && item==QStringLiteral("Overall completion")) heading(QStringLiteral("Completion"));
            if(active_tab==ProgressTab && item==QStringLiteral("Boss remains")) heading(QStringLiteral("Checklist"));
            auto* entry=new QListWidgetItem(item,rail);entry->setData(Qt::UserRole,item);
            if(active_tab==ProgressTab && tools) for(const auto& row:tools->progress.Rows) {
                if(DesktopSave::Text(row.Key)!=item || !row.Report) continue;
                auto lines=row.Report();
                if(lines.empty()) break;
                auto first=lines.front();
                if (first.tile >= 0 && !trackerAtlas.isNull()) {
                    const auto tile = trackerAtlas.copy(first.tile % 12 * 42, first.tile / 12 * 42, 42, 42);
                    QIcon icon(tile);
                    icon.addPixmap(tile, QIcon::Selected);
                    entry->setIcon(icon);
                }
                if(row.ReportMeter) entry->setData(SectionDelegate::ValueRole,DesktopSave::Text(first.value));
            }
            if(item==desired) rail->setCurrentItem(entry);
        }


        rail->blockSignals(false);
        page = desired;
        tab_saved_page[active_tab] = page;
        Render();
    }
    void Bool(const QString& label, const QString& key, bool fallback = false) {
        auto* c = new DesktopSave::ToggleCard(label);
        c->setChecked(Presentation().value(key).toBool(fallback));
        box->addWidget(c);
        connect(c, &QCheckBox::toggled, this, [key](bool value) { Set(key, value); });
    }
    void Number(const QString& label, const QString& key, double fallback, double min, double max,
                double step = 1) {
        auto* row = new QHBoxLayout;
        auto* caption = new QLabel(label);
        caption->setWordWrap(true);
        row->addWidget(caption, 1);
        const double value=Presentation().value(key).toDouble(fallback);
        auto format=[step](double v){return QString::number(v,'f',step<1?2:0);};
        auto* amount=new QLabel(format(value));
        row->addWidget(amount);
        QToolButton* reset=nullptr;
        if(page==QStringLiteral("Camera")){
            reset=new QToolButton;reset->setText(QStringLiteral("↺"));
            reset->setAccessibleName(QStringLiteral("Reset ")+label);
            reset->setToolTip(reset->accessibleName());row->addWidget(reset);
        }
        box->addLayout(row);
        auto* slider=new QSlider(Qt::Horizontal);
        slider->setAccessibleName(label);slider->setRange(0,qRound((max-min)/step));
        slider->setValue(qRound((value-min)/step));slider->setTracking(false);
        box->addWidget(slider);
        if(reset) connect(reset,&QToolButton::clicked,slider,[=]{slider->setValue(qRound((fallback-min)/step));});
        connect(slider,&QSlider::sliderMoved,amount,[=](int v){amount->setText(format(min+v*step));});
        connect(slider,&QSlider::valueChanged,amount,[=](int v){
            amount->setText(format(min+v*step));Set(key,min+v*step);
        });
    }
    void Choice(const QString& label, const QStringList& choices, int current,
                std::function<void(int)> callback) {
        auto* combo = new DesktopRows::Choice(label,box);
        combo->addItems(choices);
        combo->setCurrentIndex(current);
        box->addWidget(combo);
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, std::move(callback));
    }
    void NativeBool(const QString& label, const QString& section, const QString& key, bool fallback,
                    std::atomic<int>* command = nullptr) {
        QSettings ini(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
        auto* c = new DesktopSave::ToggleCard(label);
        c->setChecked(ini.value(section + QStringLiteral("/") + key, fallback).toBool());
        box->addWidget(c);
        connect(c, &QCheckBox::toggled, this, [=, this](bool value) {
            if (running && command) {
                command->store(value);
                return;
            }
            QSettings out(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
            out.setValue(section + QStringLiteral("/") + key, value);
            out.setValue(section + QStringLiteral("/") + key + QStringLiteral("/default"), false);
            out.sync();
        });
    }
    void Generate(bool dark, bool twilight = false) {
        if (running) {
            QMessageBox::information(
                this, QStringLiteral("Mod setup"),
                QStringLiteral("Return to the startup screen before generating a mod."));
            return;
        }
        const auto prefs = Read(PrefsPath());
        const auto mm = GameFolder::Rom();
        const auto oot =
            prefs.value(twilight ? QStringLiteral("tp_rom") : QStringLiteral("oot_rom")).toString();
        if (mm.isEmpty() || oot.isEmpty()) {
            QMessageBox::information(
                this, QStringLiteral("Mod setup"),
                QStringLiteral("Select your MM3D ROM and the source ROM for this mod first."));
            return;
        }
        if (!QFileInfo::exists(Root() + QStringLiteral("/user/setup/ready.json"))) {
            const auto error = GameFolder::Prepare();
            if (!error.isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Game setup"), error);
                return;
            }
            DesktopImport::ApplyPendingSettings();
        }
        QProgressDialog progress(QStringLiteral("Preparing…"), QString{}, 0, 0, this);
        progress.setWindowTitle(twilight ? QStringLiteral("Creating Twilight Princess Link")
                                : dark   ? QStringLiteral("Creating Dark Link")
                                         : QStringLiteral("Creating Adult Link"));
        progress.setWindowModality(Qt::WindowModal);
        progress.setCancelButton(nullptr);
        progress.show();
#ifdef Q_OS_MACOS
        const QString python =
            QDir(QCoreApplication::applicationDirPath())
                .absoluteFilePath(QStringLiteral("../Resources/runtime/python/bin/python3"));
#elif defined(Q_OS_WIN)
        const QString python = GameFolder::PackageRoot() + QStringLiteral("/runtime/python/python.exe");
#else
        const QString python =
            GameFolder::PackageRoot() + QStringLiteral("/runtime/tp-python/python/bin/python3");
#endif
        QProcess process;
        QEventLoop loop;
        QByteArray pending;
        QJsonObject result;
        connect(&process, &QProcess::readyReadStandardOutput, this, [&] {
            pending += process.readAllStandardOutput();
            while (pending.contains('\n')) {
                const auto at = pending.indexOf('\n');
                const auto line = QJsonDocument::fromJson(pending.left(at)).object();
                pending.remove(0, at + 1);
                if (line.contains(QStringLiteral("progress")))
                    progress.setLabelText(line.value(QStringLiteral("progress")).toString());
                if (line.contains(QStringLiteral("stage")))
                    result = line;
            }
        });
        connect(&process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &loop,
                &QEventLoop::quit);
        connect(&process, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
        QStringList args{QStringLiteral("-E"),
                         QStringLiteral("-s"),
                         QStringLiteral("-B"),
                         GameFolder::PackageRoot() +
                             (twilight ? QStringLiteral("/tools/mm3d/generate_tp_mod.py")
                                       : QStringLiteral("/tools/mm3d/mod_import/generate.py")),
                         QStringLiteral("--root"),
                         Root(),
                         QStringLiteral("--mm-rom"),
                         mm,
                         twilight ? QStringLiteral("--tp-rom") : QStringLiteral("--oot-rom"),
                         oot};
        if (twilight)
            args << QStringLiteral("--package") << GameFolder::PackageRoot();
        if (dark)
            args << QStringLiteral("--dark");
        process.start(python, args);
        loop.exec();
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
            !result.contains(QStringLiteral("stage"))) {
            QMessageBox::warning(this, QStringLiteral("Mod setup"),
                                 QString::fromUtf8(process.readAllStandardError()).right(2000));
            return;
        }
        try {
            progress.setLabelText(QStringLiteral("Importing matching textures…"));
            QApplication::processEvents();
            const auto stage = result.value(QStringLiteral("stage")).toString();
            const auto root = Root(), pack = prefs
                                                 .value(twilight ? QStringLiteral("tp_textures")
                                                                 : QStringLiteral("oot_textures"))
                                                 .toString();
            QFutureWatcher<QString> watcher;
            QEventLoop finishing;
            connect(&watcher, &QFutureWatcher<QString>::finished, &finishing, &QEventLoop::quit);
            watcher.setFuture(QtConcurrent::run([stage, root, pack, dark, twilight] {
                try {
                    DesktopImport::Finalize(stage, root, pack, dark, twilight);
                    return QString{};
                } catch (const std::exception& error) {
                    return QString::fromUtf8(error.what());
                }
            }));
            finishing.exec();
            const auto failure = watcher.result();
            if (!failure.isEmpty())
                throw std::runtime_error(failure.toStdString());
            Set(QStringLiteral("pak_link_model"), false);
            Set(QStringLiteral("twilight_link_model"), twilight);
            Set(QStringLiteral("adult_link_model"), !dark && !twilight);
            Set(QStringLiteral("dark_link_model"), dark && !twilight);
            progress.close();
            QMessageBox::information(
                this, QStringLiteral("Mod ready"),
                QString(
                    QStringLiteral("Created %1 model variants and imported %2 adult voice clips."))
                    .arg(result.value(QStringLiteral("variants")).toInt())
                    .arg(result.value(QStringLiteral("clips")).toInt()));
            Render();
        } catch (const std::exception& error) {
            QMessageBox::warning(this, QStringLiteral("Mod setup"),
                                 QString::fromUtf8(error.what()));
        }
    }
    void ImportPak() {
        if (running) return;
        const auto file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Import PAK player model"), {},
            QStringLiteral("ModLoader64 model packages (*.pak *.PAK)"));
        if (file.isEmpty()) return;
        if (!QFileInfo::exists(Root() + QStringLiteral("/user/setup/ready.json"))) {
            const auto error = GameFolder::Prepare();
            if (!error.isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("PAK import"), error);
                return;
            }
            DesktopImport::ApplyPendingSettings();
        }
#ifdef Q_OS_MACOS
        const auto python = QDir(QCoreApplication::applicationDirPath())
            .absoluteFilePath(QStringLiteral("../Resources/runtime/python/bin/python3"));
#elif defined(Q_OS_WIN)
        const auto python = GameFolder::PackageRoot() + QStringLiteral("/runtime/python/python.exe");
#else
        const auto python = GameFolder::PackageRoot() +
            QStringLiteral("/runtime/tp-python/python/bin/python3");
#endif
        QProgressDialog progress(QStringLiteral("Reading the model package…"), QString{}, 0, 0, this);
        progress.setWindowTitle(QStringLiteral("Importing PAK player model"));
        progress.setWindowModality(Qt::WindowModal);
        progress.setCancelButton(nullptr);
        progress.show();
        QProcess process;
        QEventLoop loop;
        QByteArray pending;
        QJsonObject result;
        QString failure;
        const auto readOutput = [&] {
            pending += process.readAllStandardOutput();
            while (pending.contains('\n')) {
                const auto at = pending.indexOf('\n');
                const auto line = QJsonDocument::fromJson(pending.left(at)).object();
                pending.remove(0, at + 1);
                if (line.contains(QStringLiteral("progress")))
                    progress.setLabelText(line.value(QStringLiteral("progress")).toString());
                if (line.value(QStringLiteral("installed")).toBool()) result = line;
                if (line.contains(QStringLiteral("error")))
                    failure = line.value(QStringLiteral("error")).toString();
            }
        };
        connect(&process, &QProcess::readyReadStandardOutput, this, readOutput);
        connect(&process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &loop,
                &QEventLoop::quit);
        connect(&process, &QProcess::errorOccurred, &loop, [&](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) failure = QStringLiteral("Could not start the bundled PAK importer.");
            loop.quit();
        });
        QTimer::singleShot(0, &loop, [&] {
            process.start(python, {QStringLiteral("-E"), QStringLiteral("-s"), QStringLiteral("-B"),
                GameFolder::PackageRoot() + QStringLiteral("/tools/mm3d/import_pak.py"),
                QStringLiteral("--root"), Root(), QStringLiteral("--package"), GameFolder::PackageRoot(),
                QStringLiteral("--mm-rom"), GameFolder::Rom(), QStringLiteral("--model"), file});
        });
        loop.exec();
        readOutput();
        progress.close();
        if (!failure.isEmpty() || process.exitStatus() != QProcess::NormalExit ||
            process.exitCode() != 0 || !result.value(QStringLiteral("installed")).toBool()) {
            if (failure.isEmpty()) failure = QString::fromUtf8(process.readAllStandardError()).right(2000);
            QMessageBox::warning(this, QStringLiteral("PAK import"), failure.isEmpty()
                ? QStringLiteral("Import did not complete. The previous imported model is preserved.") : failure);
            return;
        }
        Set(QStringLiteral("pak_link_model"), true);
        Set(QStringLiteral("twilight_link_model"), false);
        Set(QStringLiteral("adult_link_model"), false);
        Set(QStringLiteral("dark_link_model"), false);
        QMessageBox::information(this, QStringLiteral("PAK model ready"),
            QStringLiteral("Imported ") + result.value(QStringLiteral("name")).toString().left(256) +
            QStringLiteral(". Start the game to use it."));
        Render();
    }
    void Models() {
        Heading(box, QStringLiteral("Appearance"));
        const auto data = Presentation();
        int model = data.value(QStringLiteral("pak_link_model")).toBool() ? 4
                    : data.value(QStringLiteral("twilight_link_model")).toBool() ? 3
                    : data.value(QStringLiteral("dark_link_model")).toBool()   ? 2
                    : data.value(QStringLiteral("adult_link_model")).toBool()  ? 1
                                                                               : 0;
        Choice(QStringLiteral("Player model"),
               {QStringLiteral("Original Link"), QStringLiteral("Adult Link"),
                QStringLiteral("Dark Link"), QStringLiteral("Twilight Princess Link"),
                QStringLiteral("PAK Importer")},
               model, [this](int index) {
                   Set(QStringLiteral("pak_link_model"), index == 4);
                   Set(QStringLiteral("twilight_link_model"), index == 3);
                   Set(QStringLiteral("adult_link_model"), index == 1);
                   Set(QStringLiteral("dark_link_model"), index == 2);
                   Render();
               });
        if (model == 4) {
            const auto imported = Read(Root() + QStringLiteral("/user/load/mm3d-models/pak-import/import.json"));
            Note(box, imported.isEmpty() ? QStringLiteral("No PAK model imported.")
                : QStringLiteral("Imported model: ") + imported.value(QStringLiteral("source_name")).toString().left(256));
            Button(box, QStringLiteral("Import PAK file"), [this] { ImportPak(); })
                ->setEnabled(!running && !GameFolder::Rom().isEmpty());
            Note(box, QStringLiteral("Select a ModLoader64 .pak player-model package. Uses native MM3D equipment, abilities and voices. Import before gameplay; restart after changing models. Human Link rigs are supported; transformation forms and custom scripts are not imported."));
            return;
        }
        if (model == 1) {
            Choice(QStringLiteral("Link’s tunic color"),
                   {QStringLiteral("Green (Kokiri)"), QStringLiteral("Blue (Zora)"),
                    QStringLiteral("Red (Goron)"), QStringLiteral("Purple"),
                    QStringLiteral("Black"), QStringLiteral("White"), QStringLiteral("Gold")},
                   data.value(QStringLiteral("adult_link_tunic_color")).toInt(),
                   [](int v) { Set(QStringLiteral("adult_link_tunic_color"), v); });
            Bool(QStringLiteral("Master Sword"), QStringLiteral("adult_link_master_sword"));
        }
        if (model == 3) {
            Bool(QStringLiteral("Master Sword"), QStringLiteral("twilight_link_master_sword"),
                 true);
            Note(box, QStringLiteral("TP Master Sword and sheath. Turn off to keep your MM3D "
                                     "sword. Appearance only; damage is unchanged."));
            Heading(box, QStringLiteral("Twilight Princess setup"));
            const auto prefs = Read(PrefsPath());
            Note(
                box,
                QStringLiteral("TP GameCube ROM: ") +
                    prefs.value(QStringLiteral("tp_rom")).toString(QStringLiteral("Not selected")));
            Button(box, QStringLiteral("Select your Twilight Princess ROM"), [this] {
                const auto file = QFileDialog::getOpenFileName(
                    this, QStringLiteral("Select your TP GameCube ROM"), {},
                    QStringLiteral("GameCube disc images (*.iso *.gcm *.rvz)"));
                if (!file.isEmpty()) {
                    SetPreference(QStringLiteral("tp_rom"), file);
                    Render();
                }
            })->setEnabled(!running);
            Note(box, QStringLiteral("TP textures: ") +
                          prefs.value(QStringLiteral("tp_textures"))
                              .toString(QStringLiteral("Original ROM textures")));
            Button(box, QStringLiteral("Choose your TP texture pack"), [this] {
                const auto folder = QFileDialog::getExistingDirectory(
                    this, QStringLiteral("Choose your TP texture folder"));
                if (!folder.isEmpty()) {
                    SetPreference(QStringLiteral("tp_textures"), folder);
                    Render();
                }
            })->setEnabled(!running);
            Button(box, QStringLiteral("Generate Twilight Princess Link mod"),
                   [this] { Generate(false, true); })
                ->setEnabled(!running && !GameFolder::Rom().isEmpty() &&
                             !prefs.value(QStringLiteral("tp_rom")).toString().isEmpty());
            Note(box, QStringLiteral(
                          "Includes TP action voices. Searches the selected texture folder and all "
                          "subfolders. Supports PNG and ASTC DDS replacements. Cap animation, "
                          "facial expressions, and mask fitting remain unfinished. Generate before "
                          "gameplay and restart the game after changing models."));
            return;
        }
        Note(box, QStringLiteral(
                      "Imported models include adult voices. Restart the game after changing "
                      "models. Normal MM3D abilities and transformation forms are retained."));
        Heading(box, QStringLiteral("Mod setup"));
        const auto prefs = Read(PrefsPath());
        Note(box,
             QStringLiteral("OoT3D ROM: ") +
                 prefs.value(QStringLiteral("oot_rom")).toString(QStringLiteral("Not selected")));
        auto* rom = Button(box, QStringLiteral("Select your OoT3D ROM"), [this] {
            const auto file = QFileDialog::getOpenFileName(
                this, QStringLiteral("Select your decrypted OoT3D ROM"), {},
                QStringLiteral("Game-card dumps (*.3ds *.cci)"));
            if (!file.isEmpty()) {
                SetPreference(QStringLiteral("oot_rom"), file);
                Render();
            }
        });
        rom->setEnabled(!running);
        Note(box, QStringLiteral("OoT3D textures: ") +
                      prefs.value(QStringLiteral("oot_textures"))
                          .toString(QStringLiteral("Original ROM textures")));
        auto* tex = Button(box, QStringLiteral("Choose your OoT3D texture pack"), [this] {
            const auto dir = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Choose your existing OoT3D texture folder"));
            if (!dir.isEmpty()) {
                SetPreference(QStringLiteral("oot_textures"), dir);
                Render();
            }
        });
        tex->setEnabled(!running);
        Button(box, QStringLiteral("Generate Adult Link mod"), [this] { Generate(false); })
            ->setEnabled(!running && !GameFolder::Rom().isEmpty() &&
                         !prefs.value(QStringLiteral("oot_rom")).toString().isEmpty());
        Button(box, QStringLiteral("Generate Dark Link mod"), [this] { Generate(true); })
            ->setEnabled(!running && !GameFolder::Rom().isEmpty() &&
                         !prefs.value(QStringLiteral("oot_rom")).toString().isEmpty());
        Note(box, QStringLiteral("Reads your own decrypted ROMs and copies only matching "
                                 "replacement textures. Original ROMs, texture packs, and saves "
                                 "are preserved. Generation is available before gameplay."));
    }
    void Graphics() {
        const auto data = Presentation();
        int mode = !data.value(QStringLiteral("interpolation_60fps")).toBool(true) ? 0
                         : data.value(QStringLiteral("interpolation_cpu_vertices")).toBool(true)
                             ? 1
                             : 2;
        if(page==QStringLiteral("Frame rate")) {
        QStringList modes{QStringLiteral("Original 30 FPS"), QStringLiteral("60 FPS CPU interpolation"),
                          QStringLiteral("60 FPS GPU interpolation")};
#ifdef ENABLE_MM3D_GAME_FOLDER
        modes.append(QStringLiteral("120 FPS (experimental, USA Rev 1)"));
        if (data.value(QStringLiteral("native_120fps")).toBool())
            mode = 3;
#endif
        Choice(QStringLiteral("Frame rate"), modes, mode, [this, mode](int v) {
                   QTimer::singleShot(0, this, [this, mode, v] {
#ifdef ENABLE_MM3D_GAME_FOLDER
                       if (v == 3 || mode == 3) {
                           const QString error = running ? QStringLiteral("Quit to the launcher to change 120 FPS mode.")
                                                         : v == 3 ? PrepareHighRefresh() : QString{};
                           if (!error.isEmpty()) {
                               QMessageBox::information(this, QStringLiteral("Frame rate"), error);
                               Render();
                               return;
                           }
                       }
#endif
                       const bool interpolate = v == 1 || v == 2;
                       QJsonObject changes{{QStringLiteral("interpolation_60fps"), interpolate},
                                           {QStringLiteral("interpolation_cpu_vertices"), v != 2}};
#ifdef ENABLE_MM3D_GAME_FOLDER
                       changes.insert(QStringLiteral("native_120fps"), v == 3);
#endif
                       SetValues(changes);
                       if (interpolate || v == 3) {
                           QSettings ini(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
                           ini.setValue(QStringLiteral("Renderer/use_vsync"), true);
                           ini.setValue(QStringLiteral("Renderer/use_vsync/default"), false);
                           ini.setValue(QStringLiteral("Renderer/use_hw_shader"), v >= 2);
                           ini.setValue(QStringLiteral("Renderer/use_hw_shader/default"), false);
                           ini.sync();
                       }
                       Render();
                   });
               });
        return;
        }
        if(page==QStringLiteral("Camera")) {
        Number(QStringLiteral("Field of View"), QStringLiteral("game_camera_fov"), 65, 45, 70, .5);
        Number(QStringLiteral("Cutscene Field of View"), QStringLiteral("cutscene_camera_fov"), 49,
               45, 70, .5);
        Number(QStringLiteral("Camera Distance (x)"), QStringLiteral("camera_distance"), 1, .5, 3,
               .05);
        Button(box, QStringLiteral("Reset current camera"), [] {
            CameraDistance::RequestReset();
        })->setEnabled(running);
        Number(QStringLiteral("Enemy / NPC draw distance"), QStringLiteral("actor_draw_distance"),
               1, 1, 3, .05);
        Number(QStringLiteral("Vegetation / prop draw distance"),
               QStringLiteral("prop_draw_distance"), 1, 1, 3, .05);
        return;
        }
        if(page==QStringLiteral("Display")) {
            QSettings ini(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
            QStringList choices;
            for(int i=1;i<=9;++i)choices << QStringLiteral("%1×").arg(i);
            Choice(QStringLiteral("Internal resolution"),choices,
                   ini.value(QStringLiteral("Renderer/resolution_factor"),4).toInt()-1,[this](int i){
                QSettings settings(DesktopImport::NativeSettingsPath(),QSettings::IniFormat);
                settings.setValue(QStringLiteral("Renderer/resolution_factor"),i+1);
                settings.setValue(QStringLiteral("Renderer/resolution_factor/default"),false);
                if(running) PlayerSettings::set_resolution.store(i+1);
            });
            if(running) Button(box,QStringLiteral("Toggle fullscreen"),[]{PlayerSettings::fullscreen.store(true);CloseSettings();});
            return;
        }
        if(page==QStringLiteral("Renderer")) {
        Bool(QStringLiteral("Disable fog"), QStringLiteral("disable_fog"));
        Bool(QStringLiteral("Fix bloom"), QStringLiteral("fix_bloom"), true);
        if (mode == 0)
            NativeBool(QStringLiteral("Hardware shaders"), QStringLiteral("Renderer"),
                       QStringLiteral("use_hw_shader"), false,
                       &PlayerSettings::set_hardware_shaders);
        NativeBool(QStringLiteral("VSync"), QStringLiteral("Renderer"), QStringLiteral("use_vsync"),
                   true, &PlayerSettings::set_vsync);
        NativeBool(QStringLiteral("Remember compiled shaders"), QStringLiteral("Renderer"),
                   QStringLiteral("use_disk_shader_cache"), false, &PlayerSettings::set_cache);
        NativeBool(QStringLiteral("Async shader compilation"), QStringLiteral("Renderer"),
                   QStringLiteral("async_shader_compilation"), false,
                   &PlayerSettings::set_async_shaders);
        return;
        }
        NativeBool(QStringLiteral("Use custom textures"), QStringLiteral("Utility"),
                   QStringLiteral("custom_textures"), false, &PlayerSettings::set_textures);
        Note(box, Read(PrefsPath())
                      .value(QStringLiteral("textures"))
                      .toString(QStringLiteral("Using the app texture folder")));
        Button(box, QStringLiteral("Choose texture folder"), [this] {
            const auto dir = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Choose your existing MM3D texture folder"));
            if (!dir.isEmpty()) {
                SetPreference(QStringLiteral("textures"), dir);
                Render();
            }
        });
        Button(box, QStringLiteral("Use app texture folder"), [this] {
            SetPreference(QStringLiteral("textures"), {});
            Render();
        });
        Note(box, QStringLiteral("Use an existing Azahar texture pack directly. Folder changes "
                                 "apply on the next game launch."));
    }
    void Hud() {
        Number(QStringLiteral("Overall HUD scale"), QStringLiteral("player_hud_scale"), 0, -10, 10);
        Number(QStringLiteral("Overall HUD opacity"), QStringLiteral("player_hud_opacity"), 1, 0, 1,
               .05);
        Number(QStringLiteral("Top padding"), QStringLiteral("player_hud_top_padding"), 0, 0, 40);
        Number(QStringLiteral("Bottom padding"), QStringLiteral("player_hud_bottom_padding"), 0, 0,
               40);
        Number(QStringLiteral("Location banner Y"), QStringLiteral("player_hud_banner_y"), 0, -240,
               240);
        Number(QStringLiteral("Location banner darkness"),
               QStringLiteral("player_hud_banner_darkness"), 0, 0, 1, .05);
        const QStringList keys{QStringLiteral("dpad"),    QStringLiteral("magic"),
                               QStringLiteral("hearts"),  QStringLiteral("buttons"),
                               QStringLiteral("minimap"), QStringLiteral("clock"),
                               QStringLiteral("rupees"),  QStringLiteral("minigame"),
                               QStringLiteral("carrots"), QStringLiteral("timer")},
            labels{QStringLiteral("D-pad"),         QStringLiteral("Magic meter"),
                   QStringLiteral("Hearts"),        QStringLiteral("Buttons"),
                   QStringLiteral("Minimap"),       QStringLiteral("Clock"),
                   QStringLiteral("Rupees"),        QStringLiteral("Minigame counter"),
                   QStringLiteral("Epona carrots"), QStringLiteral("Timer")};
        for (int i = 0; i < keys.size(); ++i) {
            auto* group = new QGroupBox(labels[i]);
            auto* rows = new QVBoxLayout(group);
            auto* outer = box;
            box = rows;
            Number(QStringLiteral("Scale"),
                   QStringLiteral("player_hud_") + keys[i] + QStringLiteral("_scale"), 0, -10, 10);
            Number(QStringLiteral("X position"),
                   QStringLiteral("player_hud_") + keys[i] + QStringLiteral("_x"), 0, -400, 400);
            Number(QStringLiteral("Y position"),
                   QStringLiteral("player_hud_") + keys[i] + QStringLiteral("_y"), 0, -240, 240);
            if (keys[i] == QStringLiteral("hearts"))
                Number(QStringLiteral("Heart spacing"), QStringLiteral("player_hud_heart_spacing"),
                       0, -40, 40);
            if (keys[i] == QStringLiteral("magic"))
                Number(QStringLiteral("Height"), QStringLiteral("player_hud_magic_height"), 0, -10,
                       10);
            if (keys[i] == QStringLiteral("minimap"))
                Number(QStringLiteral("Opacity"), QStringLiteral("minimap_opacity"), .85, 0, 1,
                       .05);
            if (keys[i] == QStringLiteral("buttons"))
                for (const auto& button :
                     QStringList{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("i"),
                                 QStringLiteral("ii"), QStringLiteral("a"), QStringLiteral("b")}) {
                    Number(button.toUpper() + QStringLiteral(" X"),
                           QStringLiteral("player_hud_button_") + button + QStringLiteral("_x"), 0,
                           -400, 400);
                    Number(button.toUpper() + QStringLiteral(" Y"),
                           QStringLiteral("player_hud_button_") + button + QStringLiteral("_y"), 0,
                           -240, 240);
                }
            box = outer;
            box->addWidget(group);
        }
    }
    QString normalStyle;
    void ApplyContrast() {
        const bool on=Presentation().value(QStringLiteral("high_contrast_settings")).toBool();
        setProperty("highContrast", on);
        if (rail) rail->setProperty("highContrast", on);
        setStyleSheet(normalStyle+(on?QStringLiteral("QDialog,QWidget#Panel,QListWidget{background:black;color:white;} QLabel,QLabel#Hint,QCheckBox,QPushButton,QComboBox{color:white;} QListWidget::item:selected,QWidget#TrackerRow:focus{border:2px solid white;background:#42226b;}"):QString{}));
    }
    void GameplayCheats() {
        if(!running){Note(box,QStringLiteral("Load a game to use cheats."));return;}
        const auto [ready,continuous,pending,result]=SimpleCheats::SessionState();
        Note(box,QStringLiteral("One-time cheats apply when you resume. Inventory changes can be saved with the game."));
        auto* status=new QLabel;status->setWordWrap(true);status->setObjectName(QStringLiteral("Hint"));
        box->addWidget(status);
        auto updateStatus=[status](const QString& text){status->setText(text);status->setVisible(!text.isEmpty());};
        const auto unavailable=QStringLiteral("Load a supported save to use cheats.");
        const auto queued=QStringLiteral("Cheat queued. Resume the game to apply.");
        updateStatus(!ready?unavailable:pending?queued:result>0?QStringLiteral("Cheat applied."):
                     result<0?QStringLiteral("Cheat could not be applied."):QString{});
        Heading(box,QStringLiteral("One-time cheats"));
        for(unsigned i=0;i<SimpleCheats::Count;++i) {
            auto* action=Button(box,QString::fromUtf8(SimpleCheats::Labels[i]),[=]{
                updateStatus(SimpleCheats::RequestAction(i)?queued:unavailable);
            });
            action->setAccessibleDescription(QString::fromUtf8(SimpleCheats::Help[i]));
            action->setToolTip(action->accessibleDescription());action->setEnabled(ready);
        }
        Heading(box,QStringLiteral("Infinite resources"));
        Note(box,QStringLiteral("These cheats last until you turn them off or quit the game."));
        QList<QCheckBox*> toggles;
        for(int i=0;i<int(SimpleCheats::Ammunition.size())+2;++i) {
            const char* label=i<int(SimpleCheats::Ammunition.size())?SimpleCheats::Ammunition[i].label:
                i==int(SimpleCheats::Ammunition.size())?"Infinite health":"Infinite magic";
            auto* toggle=new DesktopSave::ToggleCard(QString::fromUtf8(label));
            toggle->setChecked(continuous&(1<<i));toggle->setEnabled(ready || toggle->isChecked());
            box->addWidget(toggle);toggles.append(toggle);
            connect(toggle,&QCheckBox::toggled,toggle,[=](bool on){
                if(!SimpleCheats::SetContinuous(i,on)){
                    const QSignalBlocker block(toggle);toggle->setChecked(!on);updateStatus(unavailable);
                }
            });
        }
        Button(box,QStringLiteral("Turn off all infinite cheats"),[toggles]{
            SimpleCheats::SetContinuous(-1,false);
            for(auto* t:toggles){const QSignalBlocker block(t);t->setChecked(false);}
        });
    }
    void Render() {
        auto* content = new QWidget;
        content->setObjectName(QStringLiteral("Panel"));
        box = new QVBoxLayout(content);
        box->setContentsMargins(detailInset, 6, detailInset, 20);
        box->setSizeConstraint(QLayout::SetMinAndMaxSize);
        box->setSpacing(14);
        detailTitle->setText(page);
        static const QMap<QString,QString> descriptions{
            {QStringLiteral("Appearance"),QStringLiteral("Scale the Settings interface and choose the launcher icon.")},
            {QStringLiteral("Language"),QStringLiteral("Choose the in-game language and performance overlay.")},
            {QStringLiteral("Data"),QStringLiteral("Manage your ROM, save storage location, and custom translations.")},
            {QStringLiteral("Custom translation pack"),QStringLiteral("Import or remove RomFS fan translation packs while keeping ReMasked HUD layouts.")},
            {QStringLiteral("Display"),QStringLiteral("Choose the internal rendering resolution and display options.")},
            {QStringLiteral("Frame rate"),QStringLiteral("Choose the target game frame rate and interpolation mode.")},
            {QStringLiteral("Renderer"),QStringLiteral("Configure shader compilation, caching, and graphics effects.")},
            {QStringLiteral("Custom textures"),QStringLiteral("Enable replacement textures and choose your texture pack folder.")},
            {QStringLiteral("Camera"),QStringLiteral("Adjust camera distance, field of view, and draw distances.")},
            {QStringLiteral("Models"),QStringLiteral("Choose or generate optional player character models.")},
            {QStringLiteral("HUD"),QStringLiteral("Scale, fade, and reposition individual gameplay HUD elements.")},
            {QStringLiteral("Game audio"),QStringLiteral("Adjust master volume, mute state, and background music.")},
            {QStringLiteral("Audio emulation"),QStringLiteral("Configure high-level audio emulation accuracy.")},
            {QStringLiteral("Game prompts"),QStringLiteral("Configure on-screen button prompts and single-screen instructions.")},
            {QStringLiteral("Motion / Gyro"),QStringLiteral("Configure gyro aiming source, H/V sensitivity, deadzone, and drift calibration.")},
            {QStringLiteral("Controller bindings"),QStringLiteral("Map controller buttons and restore the default ReMasked layout.")},
            {QStringLiteral("Sticks and triggers"),QStringLiteral("Map analog stick and D-pad axes.")},
            {QStringLiteral("Touch controls"),QStringLiteral("Configure virtual touch overlay layout, opacity, size, and face buttons.")},
            {QStringLiteral("Individual controls"),QStringLiteral("Show, hide, and resize individual on-screen touch controls.")},
            {QStringLiteral("Restoration Fixes"),QStringLiteral("Classic Majora's Mask mechanics and Project Restoration options.")},
            {QStringLiteral("Link movement"),QStringLiteral("Adjust movement speed multipliers and quality-of-life audio toggles.")},
            {QStringLiteral("Cheats"),QStringLiteral("Apply one-time item grants or toggle continuous gameplay cheats.")},
            {QStringLiteral("Difficulty"),QStringLiteral("Customize damage taken, healing amounts, drops, and world rules.")},
            {QStringLiteral("PAK Loader"),QStringLiteral("Import a ModLoader64 .pak model file for Human Link.")},
            {QStringLiteral("About"),QStringLiteral("Majora ReMasked build and version information.")},
            {QStringLiteral("Gameplay cheats"),QStringLiteral("Apply one-time item grants or toggle continuous gameplay cheats.")},
            {QStringLiteral("Accessibility"),QStringLiteral("Adjust menu contrast and in-game reminders.")}};
        QString help=descriptions.value(page);
        if(active_tab==ProgressTab && tools) for(const auto& group:tools->progress.Rows)
            if(DesktopSave::Text(group.Key)==page && group.DynamicText) help=DesktopSave::Text(group.DynamicText());
        detailHelp->setText(help);detailHelp->setVisible(!help.isEmpty());
        if((active_tab==EditorTab || active_tab==ProgressTab)) {
            if(page==QStringLiteral("Gameplay cheats") || page==QStringLiteral("Cheats")) GameplayCheats();
            else if(tools) {
                tools->draw(active_tab==EditorTab,page,box,trackerAtlas,[this] {
                    QWidget* focused=focusWidget();
                    const auto name=focused?focused->accessibleName():QString{};
                    const int offset=scroll->verticalScrollBar()->value();
                    SelectTopTab(active_tab,page);
                    for(auto* widget:scroll->widget()->findChildren<QWidget*>())
                        if(!name.isEmpty() && widget->accessibleName()==name){widget->setFocus();break;}
                    scroll->verticalScrollBar()->setValue(offset);
                });
            } else Note(box,QStringLiteral("The Editor and Progress tracker currently support USA Rev 1."));
        } else if(page==QStringLiteral("Accessibility")) {
            auto* contrast=new DesktopSave::ToggleCard(QStringLiteral("High-contrast Settings"));
            contrast->setChecked(Presentation().value(QStringLiteral("high_contrast_settings")).toBool());
            box->addWidget(contrast);
            connect(contrast,&QCheckBox::toggled,this,[this](bool on){Set(QStringLiteral("high_contrast_settings"),on);ApplyContrast();});
            Bool(QStringLiteral("Disable low-heart beeping"),QStringLiteral("disable_low_health_beep"));
            Bool(QStringLiteral("Disable Tatl reminders"),QStringLiteral("disable_tatl_reminders"));
        } else if (page == QStringLiteral("Language")) {
            const int language = DesktopImport::GameLanguage();
            QStringList languages;
            std::vector<int> language_ids;
            for (const auto& option : PlayerSettings::GameLanguageOptions()) {
                languages << QString::fromUtf8(option.name);
                language_ids.push_back(option.id);
            }
            const auto current = std::find(language_ids.begin(), language_ids.end(), language);
            Choice(QStringLiteral("Game language"),
                   languages, current == language_ids.end() ? 0 : int(current - language_ids.begin()),
                   [this, language_ids](int index) {
                       if (!DesktopImport::SetGameLanguage(language_ids.at(index))) {
                           QMessageBox::warning(this, QStringLiteral("Game language"),
                                                QStringLiteral("Could not save the game language. Try selecting it again."));
                           Render();
                       }
                   });
            Note(box, running ? QStringLiteral("Restart the game to apply. Settings menus remain in English.")
                              : QStringLiteral("Applies when you start the game. Settings menus remain in English."));
            Bool(QStringLiteral("Show frame rate"),QStringLiteral("show_performance"));
        } else if (page==QStringLiteral("Appearance")) {
            Heading(box,QStringLiteral("Icon selection"));
            auto* icons = new QHBoxLayout;
            auto* group = new QButtonGroup(content);
            group->setExclusive(true);
            for (int index = 0; index < 5; ++index) {
                auto* option = new IconChoice;
                option->setCheckable(true);
                option->setChecked(index == SelectedIcon());
                option->setIcon(QIcon(IconResource(index)));
                option->setAccessibleName(index == 0 ? QStringLiteral("Combined icon") : QStringLiteral("Icon %1").arg(index));
                option->setStyleSheet(QStringLiteral("QPushButton{background:black;border:1px solid #49404f;padding:4px;} QPushButton:checked{border:3px solid #b97df2;} QPushButton:focus{border:3px solid white;}"));
                group->addButton(option, index);
                icons->addWidget(option);
            }
            connect(group, &QButtonGroup::idClicked, this, [](int index) {
                SetPreference(QStringLiteral("launcher_icon"), QString::number(index));
                ApplyIcon();
            });
            box->addLayout(icons);
#ifdef Q_OS_MACOS
            Note(box, QStringLiteral("Changes the Dock and window icon. The app in Finder uses the combined icon."));
#elif defined(Q_OS_WIN)
            Note(box, QStringLiteral("Changes the window, taskbar, and existing shortcuts for this copy. The .exe file uses the combined icon. Pinned icons may need an app restart to refresh."));
#else
            Note(box, QStringLiteral("Changes the app icon. Your desktop may take a moment to refresh."));
#endif
            Number(QStringLiteral("Menu size"), QStringLiteral("desktop_menu_text_size"), 5, 0, 40);
            Note(box,
                 QStringLiteral(
                     "Settings save as you change them and are shared with the in-game menu."));
        } else if (page == QStringLiteral("Data")) {
            Note(box, QStringLiteral("MM3D ROM: ") + GameFolder::Rom());
            Button(box, QStringLiteral("Choose MM3D ROM"), [this] {
                const auto file = QFileDialog::getOpenFileName(
                    this, GameFolder::MissingGameMessage(), {},
                    QStringLiteral("Game-card dumps (*.3ds *.cci)"));
                if (SelectCartridge(this, file)) Render();
            })->setEnabled(!running);

#ifdef Q_OS_MACOS
            if (RomRegion::EuropeanPreview()) {
                Note(box, QStringLiteral("EUR preview saves are stored locally in a separate folder."));
            } else {
                auto* drive = new DesktopSave::ToggleCard(QStringLiteral("Sync saves with iCloud Drive"));
                drive->setChecked(Read(PrefsPath()).value(QStringLiteral("icloud_sync_saves")).toBool());
                box->addWidget(drive);
                auto* sync = Button(box, QStringLiteral("Sync saves now"), [this] { SyncCloudSaves(this, true); });
                sync->setEnabled(!running && drive->isChecked());
                connect(drive, &QCheckBox::toggled, this, [this, sync](bool enabled) {
                    auto prefs = Read(PrefsPath());
                    prefs.insert(QStringLiteral("icloud_sync_saves"), enabled);
                    try {
                        Write(PrefsPath(), prefs);
                        sync->setEnabled(!running && enabled);
                    } catch (const std::exception& error) {
                        QMessageBox::warning(this, QStringLiteral("iCloud Drive"), QString::fromUtf8(error.what()));
                    }
                });
                Button(box, QStringLiteral("Open ReMasked in iCloud Drive"), [this] {
                    const auto folder = DesktopCloud::DriveFolder();
                    if (folder.isEmpty() ||
                        !QDesktopServices::openUrl(QUrl::fromLocalFile(folder))) {
                        QMessageBox::information(this, QStringLiteral("iCloud Drive"),
                            QStringLiteral("Enable iCloud Drive on this Mac and use the same Apple Account as your iPhone."));
                    }
                });
                Note(box, QStringLiteral("Uses the same folder as ReMasked on iPhone. Saves sync when you start or quit a game. Gameplay uses local copies."));
            }
#endif
        } else if (page==QStringLiteral("Custom translation pack")) {
            Note(box, QStringLiteral("Custom translation pack: ") + DesktopImport::TranslationStatus());
            Button(box, QStringLiteral("Import translation folder…"), [this] {
                if (DesktopImport::ChooseTranslation(this, false)) Render();
            })->setEnabled(!running);
            Button(box, QStringLiteral("Remove translation pack"), [this] {
                if (DesktopImport::ChooseTranslation(this, true)) Render();
            })->setEnabled(!running);
            Note(box, QStringLiteral("Imports RomFS fan translations (e.g. message/ or font/ folders) while automatically preserving ReMasked’s single-screen HUD layouts and surviving app updates."));
        } else if (active_tab==1 && page!=QStringLiteral("HUD"))
            Graphics();
        else if (page == QStringLiteral("HUD"))
            Hud();
        else if (page == QStringLiteral("Screen layout")) {
            QSettings ini(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
            const int separate = int(Settings::LayoutOption::SeparateWindows);
            const int single = int(Settings::LayoutOption::SingleScreen);
            Choice(QStringLiteral("Screen layout"),
                   {QStringLiteral("Single screen"), QStringLiteral("Separate windows")},
                   ini.value(QStringLiteral("Layout/layout_option"), single).toInt() == separate,
                   [this,separate, single](int value) {
                       if(running) AndroidMenu::Request(AndroidMenu::SeparateWindows,value);
                       QSettings out(DesktopImport::NativeSettingsPath(), QSettings::IniFormat);
                       out.setValue(QStringLiteral("Layout/layout_option"), value ? separate : single);
                       out.setValue(QStringLiteral("Layout/layout_option/default"), false);
                   });
            NativeBool(QStringLiteral("Swap screens"), QStringLiteral("Layout"),
                       QStringLiteral("swap_screen"), false);
            Note(box, QStringLiteral("Shows the game’s touchscreen. Use your mouse to interact "
                                     "with it, then turn Swap screens off to return to gameplay."));
        } else if (page == QStringLiteral("Models"))
            Models();
        else if(page==QStringLiteral("PAK Loader")) {
            Button(box,QStringLiteral("Import PAK file"),[this]{ImportPak();})->setEnabled(!running && !GameFolder::Rom().isEmpty());
            Note(box,QStringLiteral("Choose PAK Importer under Models to use the imported player model."));
        }
        else if (page == QStringLiteral("Game prompts")) {
            Bool(QStringLiteral("Hide item menu button prompts"),
                 QStringLiteral("player_hud_hide_menu_prompts"));
            if (!RomRegion::EuropeanPreview()) {
                Bool(QStringLiteral("Single-screen game instructions"),
                     QStringLiteral("single_screen_text"), true);
                Bool(QStringLiteral("Controller neutral item prompts"),
                     QStringLiteral("controller_neutral_item_prompts"), true);
            }
        } else if (page==QStringLiteral("Motion / Gyro")) {
#ifdef ENABLE_MM3D_GAME_FOLDER
            const auto motion = Presentation();
            const double legacyGyro = motion.value(QStringLiteral("desktop_gyro_sensitivity")).toDouble(1.0);
            Choice(QStringLiteral("Motion source"), {QStringLiteral("Automatic (controller gyro)"), QStringLiteral("Profile setting"), QStringLiteral("Off")},
                   motion.value(QStringLiteral("desktop_motion_source")).toInt(), [](int v) { Set(QStringLiteral("desktop_motion_source"), v); });
            Number(QStringLiteral("Horizontal gyro sensitivity (×)"), QStringLiteral("desktop_gyro_sensitivity_x"), legacyGyro, .25, 4, .05);
            Number(QStringLiteral("Vertical gyro sensitivity (×)"), QStringLiteral("desktop_gyro_sensitivity_y"), legacyGyro, .25, 4, .05);
            Number(QStringLiteral("Gyro deadzone (%)"), QStringLiteral("desktop_gyro_deadzone"), 10, 0, 50);
            Bool(QStringLiteral("Auto-zero resting drift"), QStringLiteral("desktop_gyro_auto_zero"), true);
            Bool(QStringLiteral("Invert gyro aim X"), QStringLiteral("desktop_invert_aim_x"));
            Bool(QStringLiteral("Invert gyro aim Y"), QStringLiteral("desktop_invert_aim_y"));
            Bool(QStringLiteral("Mouse look (camera & aiming)"), QStringLiteral("mouse_look_enabled"));
            Number(QStringLiteral("Mouse sensitivity (×)"), QStringLiteral("mouse_look_sensitivity"), 1, .25, 4, .05);
            Bool(QStringLiteral("Invert mouse X"), QStringLiteral("mouse_look_invert_x"));
            Bool(QStringLiteral("Invert mouse Y"), QStringLiteral("mouse_look_invert_y"));
            Note(box, QStringLiteral("When Mouse look is enabled, click inside the game window to lock the cursor for camera orbit and first-person aiming. Press Esc or F1 to release it."));
#endif
        } else if (page==QStringLiteral("Controller bindings")) {
            DesktopImport::BindingControls(box, this);
            if(running) {
                Button(box,QStringLiteral("Configure controller / keyboard"),[]{PlayerSettings::controls.store(true);CloseSettings();});
                Button(box,QStringLiteral("Fullscreen shortcut"),[]{PlayerSettings::fullscreen_shortcut.store(true);CloseSettings();});
                Button(box,QStringLiteral("Custom textures shortcut"),[]{PlayerSettings::textures_shortcut.store(true);CloseSettings();});
            }
        } else if (page == QStringLiteral("Audio emulation")) {
            Bool(QStringLiteral("Accurate HLE audio"), QStringLiteral("accurate_hle_audio"), true);
        } else if (page==QStringLiteral("Game audio")) {
            Bool(QStringLiteral("Mute music"), QStringLiteral("mute_music"));
            DesktopImport::VolumeControl(box, running);
        } else if (page == QStringLiteral("Difficulty")) {
            Number(QStringLiteral("Damage taken"), QStringLiteral("damage_multiplier"), 1, 1, 16);
            Number(QStringLiteral("Red potion healing"), QStringLiteral("red_potion_hearts"), 20, 1,
                   20);
            Number(QStringLiteral("Blue potion healing"), QStringLiteral("blue_potion_hearts"), 20,
                   1, 20);
            Number(QStringLiteral("Bottled fairy healing"), QStringLiteral("bottled_fairy_hearts"),
                   10, 1, 20);
            for (const auto& item : std::initializer_list<std::pair<QString, QString>>{
                     {QStringLiteral("Weaker enhanced defense"),
                      QStringLiteral("weaker_enhanced_defense")},
                     {QStringLiteral("Disable heart drops"), QStringLiteral("disable_heart_drops")},
                     {QStringLiteral("Disable rupee drops"), QStringLiteral("disable_rupee_drops")},
                     {QStringLiteral("Disable fairy drops"), QStringLiteral("disable_fairy_drops")},
                     {QStringLiteral("Disable magic drops"), QStringLiteral("disable_magic_drops")},
                     {QStringLiteral("Disable ammo pickups"),
                      QStringLiteral("disable_ammo_pickups")},
                     {QStringLiteral("Lose rupees on death"),
                      QStringLiteral("lose_rupees_on_death")},
                     {QStringLiteral("World ends on death"), QStringLiteral("world_ends_on_death")},
                     {QStringLiteral("Dying moves time forward 6 hours"),
                      QStringLiteral("advance_six_hours_on_death")},
                     {QStringLiteral("Fast time"), QStringLiteral("fast_time")},
                     {QStringLiteral("Increase purchase prices and fees"),
                      QStringLiteral("double_prices")}})
                Bool(item.first, item.second);
            if (!RomRegion::EuropeanPreview())
                Number(QStringLiteral("Price multiplier"), QStringLiteral("price_multiplier"), 2, 2, 3);
        } else if (page == QStringLiteral("Restoration Fixes")) {
            Bool(QStringLiteral("Bombers don’t approach automatically"),
                 QStringLiteral("disable_bomber_approach"));
            Bool(QStringLiteral("Activate owl statues with a sword"),
                 QStringLiteral("sword_activate_owls"));
            if (!RomRegion::EuropeanPreview()) {
                Bool(QStringLiteral("Classic Song of Double Time"),
                     QStringLiteral("classic_double_time"));
                Bool(QStringLiteral("Classic saving"), QStringLiteral("classic_saving"));
            }
            auto* details = new QWidget;
            auto* entries = new QVBoxLayout(details);
            entries->setContentsMargins(0, 4, 0, 4);
            entries->setSpacing(8);
            Heading(entries, QStringLiteral("Link’s forms"));
            Note(entries, QStringLiteral("Swim quickly as Zora Link without spending magic, carry momentum across water as Deku Link, and hold A to roll as Goron Link. The D-pad gives quick access to transformation masks."));
            Heading(entries, QStringLiteral("Boss fights"));
            Note(entries, QStringLiteral("Odolwa, Goht, and Gyorg lose their oversized eye targets. Odolwa blocks less and takes damage more reliably. Twinmold takes fewer cycles, and the red Twinmold keeps its hit count when it burrows."));
            Heading(entries, QStringLiteral("Ice Arrows"));
            Note(entries, QStringLiteral("Freeze water throughout Great Bay Temple and in additional outdoor areas. The sparkling hints on freezable water are removed."));
            Heading(entries, QStringLiteral("Songs and the Notebook"));
            Note(entries, QStringLiteral("The Inverted Song of Time generally slows time to one-third speed. Repeat performances of the Elegy of Emptiness and Song of Soaring are shortened, and Notebook updates appear faster."));
            Heading(entries, QStringLiteral("World and progression"));
            Note(entries, QStringLiteral("Deku Palace and Woodfall platforms move before Link steps on them. Stone Tower blocks move faster, Captain Keeta runs at his original pace, and Link can leave sword training early. Cutscenes have fewer interruptions from Bombers and the hint stone."));
            Heading(entries, QStringLiteral("Bug fixes"));
            Note(entries, QStringLiteral("Collecting a fourth Piece of Heart plays the Heart Container sound. Targeting can reset the free camera while swimming or rolling. Fixes also prevent several freezes during the Gyorg and Twinmold fights."));
            Button(box, QStringLiteral("Included gameplay fixes"), [details] {
                details->setVisible(!details->isVisible());
            });
            box->addWidget(details);
            details->hide();
        } else if (page == QStringLiteral("Link movement")) {
            Number(QStringLiteral("Walk speed (x)"), QStringLiteral("walk_speed"), 1, .5, 3, .25);
            Number(QStringLiteral("Climb speed (x)"), QStringLiteral("climb_speed"), 1, .5, 3, .25);
            Number(QStringLiteral("Swim speed (x)"), QStringLiteral("swim_speed"), 1, .5, 3, .25);
            Button(box, QStringLiteral("Reset movement speeds"), [this] {
                for (const auto& key : {QStringLiteral("walk_speed"), QStringLiteral("climb_speed"),
                                        QStringLiteral("swim_speed")})
                    Set(QString(key), 1);
                Render();
            });
            Bool(QStringLiteral("Disable low-heart beeping"),
                 QStringLiteral("disable_low_health_beep"));
            Bool(QStringLiteral("Disable Tatl reminders"),
                 QStringLiteral("disable_tatl_reminders"));
            Heading(box, QStringLiteral("Dialogue and combat"));
            Choice(QStringLiteral("Dialogue speed"),
                   {QStringLiteral("Normal"), QStringLiteral("2×"), QStringLiteral("Instant")},
                   std::clamp(Presentation().value(QStringLiteral("dialogue_speed")).toInt(0), 0, 2),
                   [](int idx) { Set(QStringLiteral("dialogue_speed"), idx); });
            Bool(QStringLiteral("Freeze time in temples & boss rooms"),
                 QStringLiteral("stop_time_in_dungeons"));
            Bool(QStringLiteral("Cycle arrows with ZL/ZR while aiming"),
                 QStringLiteral("cycle_arrows"));
            Note(box, QStringLiteral("While aiming the bow, tap ZL (Target) or ZR (Shield) to cycle between Normal, Fire, Ice, and Light arrows without equipping separate arrow slots."));
            Heading(box, QStringLiteral("Movement assists"));
            Bool(QStringLiteral("Roll dash"), QStringLiteral("roll_dash"));
            Bool(QStringLiteral("Swim burst"), QStringLiteral("swim_burst"));
            Bool(QStringLiteral("Climb hop"), QStringLiteral("climb_hop"));
            Note(box, QStringLiteral("Roll dash: hold A after rolling to sprint. Swim burst and climb hop: tap B while surface swimming or climbing."));
        } else if (page == QStringLiteral("Cheats"))
            Note(box,
                 QStringLiteral(
                     "Cheats require a loaded save. During gameplay, use the Cheats page in this "
                     "same settings menu; availability is checked against the running game."));
        else if (page == QStringLiteral("About"))
            Note(box, QStringLiteral("Majora ReMasked %1").arg(QString::fromUtf8(Common::g_build_version)));
        if(page==QStringLiteral("About") && running) Button(box,QStringLiteral("Licenses and credits"),[]{PlayerSettings::about.store(true);CloseSettings();});
        box->addStretch();
        // A setting can rebuild its own page from a widget signal. setWidget()
        // deletes the previous page immediately, invalidating the emitting
        // combo box while Qt is still closing its popup. Retire it only once
        // the current event has finished.
        if (auto* previous = scroll->takeWidget()) {
            previous->hide();
            previous->deleteLater();
        }
        scroll->setWidget(content);
    }

public:
    SettingsDialog(QWidget* parent, bool active, const QString& initial_page = {},bool pausedTools=false)
        : QDialog(parent), running(active) {
        if(!RomRegion::EuropeanPreview() && (!running || pausedTools)) {
            tools=std::make_unique<DesktopSave::Panels>(QDir(GameFolder::User()+QStringLiteral("/sdmc/Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/title/00040000/00125500/data/00000001")),running,DesktopSave::GuestAccess(),this,[this]{return !running;});
            trackerAtlas=DesktopImport::TrackerAtlas();
        }
        setProperty("dekuiMenu", true);
        setProperty("saveToolsDialog",pausedTools);
        setWindowTitle(QStringLiteral("Majora ReMasked / Settings"));
        const int text_size =
            16 + int(Presentation().value(QStringLiteral("desktop_menu_text_size")).toInt(5) * .3);
        setStyleSheet(QString::fromUtf8(Theme) +
                      QStringLiteral(" QWidget{font-family:'Fira Sans';font-size:%1px;} QLabel#Heading{font-size:%2px;}")
                          .arg(text_size)
                          .arg(text_size + 4));
        normalStyle=styleSheet()+QStringLiteral("QWidget#TrackerRow{background:#151022;border:1px solid #402e55;border-radius:8px;} QWidget#TrackerRow:focus{border:2px solid #dab8ff;} QProgressBar::chunk{background:#b97df2;}");
        ApplyContrast();
        setWindowFlags(Qt::Widget);
        setAttribute(Qt::WA_StyledBackground);
        setGeometry(parent->rect());
        parent->installEventFilter(this);
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(34, 20, 34, 20);
        root->setSpacing(12);
        auto* header = new QHBoxLayout;
        auto* title = new QLabel(QStringLiteral("Settings"));
        title->setObjectName(QStringLiteral("Heading"));
        header->addWidget(title);
        auto* hint = new QLabel(QStringLiteral("L / R: Tabs     D-pad / Arrows: Move     Right / Enter: Edit     Esc / B: Back"));
        hint->setObjectName(QStringLiteral("Hint"));
        hint->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hint->setWordWrap(true);
        header->addWidget(hint, 1);
        root->addLayout(header);

        auto* container = new QFrame;
        container->setObjectName(QStringLiteral("SettingsContainer"));
        auto* container_layout = new QVBoxLayout(container);
        container_layout->setContentsMargins(0, 0, 0, 0);
        container_layout->setSpacing(0);

        auto* tab_bar = new QWidget;
        tab_bar->setObjectName(QStringLiteral("TopTabBar"));
        auto* tab_row = new QHBoxLayout(tab_bar);
        tab_row->setContentsMargins(0, 0, 0, 0);
        tab_row->setSpacing(0);
        const std::array<QString, TabCount> tab_names{
            QStringLiteral("General"), QStringLiteral("Graphics"), QStringLiteral("Audio"),
            QStringLiteral("Controls"), QStringLiteral("Gameplay"), QStringLiteral("Editor"),
            QStringLiteral("Progress"),QStringLiteral("Mods")};
        for (int i = 0; i < TabCount; ++i) {
            auto* btn = new SettingsTab(tab_names[i]);
            btn->setObjectName(QStringLiteral("TopTab"));
            btn->setFocusPolicy(Qt::NoFocus);
            connect(btn, &QPushButton::clicked, this, [this, i] {
                SelectTopTab(i);
                rail->setFocus();
            });
            tab_buttons[i] = btn;
            tab_row->addWidget(btn, 1);
        }
        container_layout->addWidget(tab_bar);

        auto* body = new QHBoxLayout;
        body->setContentsMargins(0, 0, 0, 0);
        body->setSpacing(0);
        rail = new QListWidget;
        rail->setMaximumWidth(26 * text_size);
        rail->setProperty("highContrast", property("highContrast"));
        rail->setItemDelegate(new SectionDelegate(rail));
        body->addWidget(rail, 42);
        scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto* detail=new QWidget;detail->setObjectName(QStringLiteral("Panel"));
        auto* detailLayout=new QVBoxLayout(detail);detailLayout->setContentsMargins(0,0,0,0);detailLayout->setSpacing(0);
        auto* headerBox=new QVBoxLayout;
        const int sidebarInset = std::max(22, qRound(text_size * 1.35));
        const int verticalInset = std::max(18, qRound(text_size * 1.15));
        detailInset = qRound(sidebarInset * 1.2);
        rail->setStyleSheet(QStringLiteral("QListWidget{padding:%1px %2px;}").arg(verticalInset).arg(sidebarInset));
        headerBox->setContentsMargins(detailInset,verticalInset,detailInset,10);headerBox->setSpacing(6);
        detailTitle=new QLabel;detailTitle->setObjectName(QStringLiteral("DetailHeading"));
        detailHelp=new QLabel;detailHelp->setWordWrap(true);detailHelp->setObjectName(QStringLiteral("Hint"));
        headerBox->addWidget(detailTitle);headerBox->addWidget(detailHelp);
        auto* line=new QFrame;line->setFixedHeight(1);line->setStyleSheet(QStringLiteral("background:#513969;"));
        headerBox->addSpacing(6);headerBox->addWidget(line);
        detailLayout->addLayout(headerBox);detailLayout->addWidget(scroll,1);
        body->addWidget(detail,58);
        container_layout->addLayout(body, 1);
        root->addWidget(container, 1);

        connect(rail, &QListWidget::currentTextChanged, this, [this](const QString& name) {
            if (name.isEmpty()) return;
            page = rail->currentItem()->data(Qt::UserRole).toString();
            tab_saved_page[active_tab] = page;
            Render();
        });
        new QShortcut(QKeySequence(Qt::Key_PageUp), this, [this] { SelectTopTab(active_tab - 1); rail->setFocus(); });
        new QShortcut(QKeySequence(Qt::Key_PageDown), this, [this] { SelectTopTab(active_tab + 1); rail->setFocus(); });
        connect(qApp, &QApplication::focusChanged, this,
                [this](QWidget*, QWidget* now) {
                    if (number_edit && now != number_edit)
                        number_edit = nullptr;
                });
        SelectTopTab(TabForPage(initial_page), initial_page);
        rail->setFocus();
    }

    static void Open(QWidget* host,bool running,const QString& page={},bool pauseAcknowledged=false,
                     std::function<void()> closed={}) {
        if(embeddedSettings) return;
        auto* pane=new SettingsDialog(host,running,page,pauseAcknowledged);
        embeddedSettings=pane;
        pane->setObjectName(QStringLiteral("EmbeddedSettings"));
        QList<QPointer<QWidget>> covered;
        if(auto* layout=host->layout();pauseAcknowledged && layout) {
            for(int i=0;i<layout->count();++i) {
                auto* w=layout->itemAt(i)->widget();
                if(w && !w->isHidden()) {covered.push_back(w);w->hide();}
            }
        }
        QObject::connect(pane,&QDialog::finished,host,[host,pane,covered,closed](int){
            embeddedSettings.clear();
            for(const auto& w:covered) if(w) w->show();
            host->setFocus(Qt::OtherFocusReason);
            pane->deleteLater();
            if(closed) closed();
        });
        pane->show();pane->raise();pane->rail->setFocus(Qt::OtherFocusReason);
    }

    bool NavigatePane(QWidget* target, int key) {
        if(key==Qt::Key_PageUp || key==Qt::Key_PageDown) {
            SelectTopTab(active_tab+(key==Qt::Key_PageUp?-1:1));
            rail->setFocus();
            return true;
        }
        auto* content = scroll->widget();
        if (!content || !target)
            return false;
        for(auto* combo:content->findChildren<QComboBox*>())
            if(auto* choice=dynamic_cast<DesktopRows::Choice*>(combo);choice && choice->navigate(target,key))
                return true;
        const bool in_rail = target == rail || rail->isAncestorOf(target);
        const bool in_content = target == content || content->isAncestorOf(target);
        if (in_content) {
            if (auto* number = qobject_cast<QAbstractSpinBox*>(target)) {
                if (key == Qt::Key_Return) {
                    number_edit = number_edit == target ? nullptr : target;
                    if (number_edit)
                        number->selectAll();
                    else
                        number->interpretText();
                    return true;
                }
                if (number_edit == target) {
                    if (key == Qt::Key_Up || key == Qt::Key_Down) {
                        if (key == Qt::Key_Up)
                            number->stepUp();
                        else
                            number->stepDown();
                        return true;
                    }
                    if (key == Qt::Key_Escape) {
                        number->interpretText();
                        number_edit = nullptr;
                        return true;
                    }
                }
            }
        }
        if(in_content && qobject_cast<QSlider*>(target) && (key==Qt::Key_Left || key==Qt::Key_Right)) return false;
        if (in_content && (key == Qt::Key_Left || ((active_tab==EditorTab || active_tab==ProgressTab) && key==Qt::Key_Escape))) {
            rail->setFocus(Qt::OtherFocusReason);
            return true;
        }

        const bool enter = in_rail && (key == Qt::Key_Right || key == Qt::Key_Return);
        const bool move = in_content && (key == Qt::Key_Up || key == Qt::Key_Down);
        if (!enter && !move)
            return false;
        auto* start = enter ? content : target;
        const auto next = [key](QWidget* widget) {
            return key == Qt::Key_Up ? widget->previousInFocusChain() : widget->nextInFocusChain();
        };
        for (auto* candidate = next(start); candidate != start; candidate = next(candidate)) {
            if (content->isAncestorOf(candidate) && candidate->isEnabled() &&
                candidate->isVisibleTo(content) && (candidate->focusPolicy() & Qt::TabFocus)) {
                candidate->setFocus(Qt::OtherFocusReason);
                scroll->ensureWidgetVisible(candidate);
                break;
            }
        }
        return true;
    }
};

bool NavigateSettingsPane(QWidget* dialog, QWidget* target, int key) {
    auto* settings = dynamic_cast<SettingsDialog*>(dialog);
    return settings && settings->NavigatePane(target, key);
}

class Backdrop final : public QWidget {
    QPixmap image;
    std::array<QPushButton*, 3> actions{};

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(QStringLiteral("#08070d")));
        if (!image.isNull()) {
            const auto scaled = image.scaled(QSize(qRound(width() * .56), qRound(height() * .78)),
                                             Qt::KeepAspectRatio, Qt::SmoothTransformation);
            p.drawPixmap(qRound(width() * .30 - scaled.width() / 2.0),
                         qRound(height() * .55 - scaled.height() / 2.0), scaled);
        }
        auto font = p.font();
        font.setPixelSize(14);
        p.setFont(font);
        p.setPen(QColor(QStringLiteral("#9993a5")));
        p.drawText(QRect(28, height() - 36, width() - 56, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("MAJORA REMASKED  ·  v%1").arg(QString::fromUtf8(Common::g_build_version)));
    }

public:
    bool Navigate(int key) {
        // At the launcher root, leaving the app is an explicit Exit action.
        if (key == Qt::Key_Escape)
            return true;
        if (key != Qt::Key_Up && key != Qt::Key_Down && key != Qt::Key_Return)
            return false;
        const auto focused = std::ranges::find(actions, focusWidget());
        if (key == Qt::Key_Return) {
            auto* action = focused == actions.end() ? actions.front() : *focused;
            QTimer::singleShot(0, action, &QAbstractButton::click);
        } else {
            const auto index = focused == actions.end() ? 0 : focused - actions.begin();
            const auto step = key == Qt::Key_Up ? actions.size() - 1 : 1;
            actions[(index + step) % actions.size()]->setFocus(Qt::OtherFocusReason);
        }
        return true;
    }

    Backdrop(QWidget* parent, std::function<void()> launch, std::function<void()> quit)
        : QWidget(parent), image(QStringLiteral(":/dekui/startup.png")) {
        setProperty("dekuiMenu", true);
        setObjectName(QStringLiteral("Startup"));
        setStyleSheet(QString::fromUtf8(Theme));
        auto* all = new QHBoxLayout(this);
        all->setContentsMargins(36, 30, 40, 32);
        all->addStretch(3);
        auto* menu = new QVBoxLayout;
        auto* title = new QLabel(QStringLiteral("Majora ReMasked"));
        title->setAlignment(Qt::AlignRight);
        title->setStyleSheet(QStringLiteral("font-weight:bold;font-size:44px;"));
        menu->addWidget(title);
        menu->addStretch();
        auto* start =
            Button(menu,
                   GameFolder::Rom().isEmpty() ? QStringLiteral("Select ROM")
                                               : QStringLiteral("Start game"),
                   [this, launch = std::move(launch)] {
                       if (GameFolder::Rom().isEmpty()) {
                           const auto file = QFileDialog::getOpenFileName(
                               this, GameFolder::MissingGameMessage(), {},
                               QStringLiteral("Game-card dumps (*.3ds *.cci)"));
                           if (!SelectCartridge(this, file)) return;
                       }
                       launch();
                   });
        start->setStyleSheet(
            QStringLiteral("text-align:right;font-size:28px;background:transparent;padding:14px;"));
        auto* settings_action =
            Button(menu, QStringLiteral("Settings"), [this] { SettingsDialog::Open(this, false); });
        auto* exit = Button(menu, QStringLiteral("Exit"), std::move(quit));
        actions = {start, settings_action, exit};
        for (int i = 0; i < menu->count(); ++i)
            if (auto* button = qobject_cast<QPushButton*>(menu->itemAt(i)->widget())) {
                button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
                menu->setAlignment(button, Qt::AlignRight);
                button->setMinimumWidth(0);
                button->setStyleSheet(QStringLiteral(
                    "QPushButton{text-align:right;font-size:26px;background:transparent;padding:"
                    "12px 6px;border:0;color:#f2f2f2;} "
                    "QPushButton:hover,QPushButton:focus{color:#f2f2f2;background:#3d1468;}"));
            }
        menu->addSpacing(20);
        all->addLayout(menu, 2);
        setFocusProxy(start);
        start->setFocus();
    }
};

bool NavigateLauncher(QWidget* dialog, int key) {
    auto* launcher = dynamic_cast<Backdrop*>(dialog);
    return launcher && launcher->Navigate(key);
}
} // namespace
#ifdef ENABLE_MM3D_GAME_FOLDER
bool ConfigureBootFrameRate(QWidget* parent) {
    const auto settings = Presentation();
    const double legacy_gyro = settings.value(QStringLiteral("desktop_gyro_sensitivity")).toDouble(1.0);
    const float sens_x = static_cast<float>(settings.value(QStringLiteral("desktop_gyro_sensitivity_x")).toDouble(legacy_gyro));
    const float sens_y = static_cast<float>(settings.value(QStringLiteral("desktop_gyro_sensitivity_y")).toDouble(legacy_gyro));
    const int deadzone = settings.contains(QStringLiteral("desktop_gyro_deadzone"))
                             ? settings.value(QStringLiteral("desktop_gyro_deadzone")).toInt(10)
                             : 10;
    const bool auto_zero = settings.contains(QStringLiteral("desktop_gyro_auto_zero"))
                               ? settings.value(QStringLiteral("desktop_gyro_auto_zero")).toBool(true)
                               : true;
    DesktopMotion::Apply(settings.value(QStringLiteral("desktop_motion_source")).toInt(),
                         sens_x, sens_y, deadzone,
                         settings.value(QStringLiteral("desktop_invert_aim_x")).toBool(),
                         settings.value(QStringLiteral("desktop_invert_aim_y")).toBool(),
                         auto_zero);
    const bool enabled = settings.value(QStringLiteral("native_120fps")).toBool();
    RequestHighRefresh(enabled);
    if (enabled) {
        const auto error = PrepareHighRefresh();
        if (!error.isEmpty()) {
            QMessageBox::warning(parent, QStringLiteral("Frame rate"), error);
            return false;
        }
        ::Settings::values.use_hw_shader.SetGlobal(true);
        ::Settings::values.use_hw_shader = true;
        ::Settings::values.use_vsync.SetGlobal(true);
        ::Settings::values.use_vsync = true;
    }
    return true;
}
#endif
void ApplySelectedIcon() {
    ApplyIcon();
}
QWidget* CreateLauncher(QWidget* parent, std::function<void()> start, std::function<void()> quit) {
    QFontDatabase::addApplicationFont(QStringLiteral(":/dekui/font.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/dekui/font-bold.ttf"));
    DesktopImport::EnsureController();
    auto* launcher = new Backdrop(parent, std::move(start), std::move(quit));
    new MenuInput(launcher);
    ApplyIcon();
    return launcher;
}
void OpenLauncherMods(QWidget* launcher) {
    SettingsDialog::Open(launcher, false, QStringLiteral("Models"));
}
void RuntimeInput() {
    if (!presentation_available.load() || SettingsOpen() || QApplication::activeModalWidget())
        return;
    static std::array<std::unique_ptr<Input::ButtonDevice>, 11> devices;
    static std::string signature;
    static std::array<bool, 11> previous{};
    const int logical[]{Settings::NativeButton::Up,    Settings::NativeButton::Down,
                        Settings::NativeButton::Left,  Settings::NativeButton::Right,
                        Settings::NativeButton::A,     Settings::NativeButton::ZL,
                        Settings::NativeButton::ZR,    Settings::NativeButton::B,
                        Settings::NativeButton::Start, Settings::NativeButton::Select};
    const auto& bindings = Settings::values.current_input_profile.buttons;
    std::string current;
    for (int i : logical)
        current += bindings[i] + "|";
    static std::string pictograph;
    static unsigned binding_ticks = 0;
    if (binding_ticks++ % 15 == 0)
        pictograph = DesktopImport::PictographBinding().toStdString();
    current += pictograph;
    if (signature != current) {
        signature = current;
        for (int i = 0; i < 10; ++i)
            devices[i] = Input::CreateDevice<Input::ButtonDevice>(bindings[logical[i]]);
        devices[10] = Input::CreateDevice<Input::ButtonDevice>(pictograph);
        previous.fill(true);
    }
    std::array<bool, 11> down{};
    for (int i = 0; i < 11; ++i)
        down[i] = devices[i] && devices[i]->GetStatus();
    const Common::ParamPackage select_binding(bindings[Settings::NativeButton::Start]);
    if (select_binding.Get("engine", "") != "sdl" && down[8] && down[9] &&
        !(previous[8] && previous[9]))
        AndroidMenu::Request(AndroidMenu::DesktopSettings);
    if (overlay_visible.load()) {
        for (int i = 0; i < 7; ++i)
            if (down[i] != previous[i])
                AndroidMenuKey(i, down[i]);
        if (down[7] && !previous[7])
            ToggleOverlay();
    }
    if (!overlay_visible.load() && down[10] && !previous[10])
        Pictograph::Request();
    if (overlay_visible.load()) Pictograph::Cancel();
    previous = down;
}
#ifdef Q_OS_MACOS
void OpenCloudSettings(QWidget* parent, bool running) {
    SettingsDialog::Open(parent, running, QStringLiteral("Data"));
}

void SyncCloudSaves(QWidget* parent, bool manual) {
    using namespace DesktopCloud;
    if (RomRegion::EuropeanPreview() ||
        !Read(PrefsPath()).value(QStringLiteral("icloud_sync_saves")).toBool())
        return;

    auto result = Sync(GameFolder::User());
    if (result.conflict) {
        QMessageBox choice(QMessageBox::Warning, QStringLiteral("iCloud save conflict"),
                           result.message, QMessageBox::Cancel, parent);
        auto* local = choice.addButton(QStringLiteral("Keep local"), QMessageBox::ActionRole);
        auto* cloud = choice.addButton(QStringLiteral("Keep iCloud"), QMessageBox::ActionRole);
        choice.exec();
        if (choice.clickedButton() != local && choice.clickedButton() != cloud)
            return;
        result = Sync(GameFolder::User(), choice.clickedButton() == local ? Resolution::Local
                                                                         : Resolution::Drive);
    }
    if (manual || !result.ok)
        QMessageBox::information(parent, QStringLiteral("ReMasked iCloud Drive"), result.message);
}
#endif

bool SettingsOpen() { return embeddedSettings && embeddedSettings->isVisible(); }
void CloseSettings() { if(embeddedSettings) embeddedSettings->reject(); }
void OpenGameSettings(QWidget* parent,int action,std::function<void()> resume) {
    QString page;
    if(action==AndroidMenu::SaveEditor) page=QStringLiteral("Gameplay cheats");
    if(action==AndroidMenu::ProgressTracker) page=QStringLiteral("Overall completion");
    SettingsDialog::Open(parent,true,page,true,std::move(resume));
}
void Settings(QWidget* parent, bool running) {
    SettingsDialog::Open(parent, running);
}
} // namespace MM3D::DesktopFrontend

// SPDX-License-Identifier: GPL-2.0-or-later
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QFontDatabase>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <cstdio>
#include "citra_qt/dekui_frontend.h"
#include "mm3d/android_menu.h"
#include "mm3d/simple_cheats.h"

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    Q_INIT_RESOURCE(dekui_frontend);
    QFontDatabase::addApplicationFont(QStringLiteral(":/dekui/font.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/dekui/font-bold.ttf"));
    QWidget game;
    game.resize(1024, 600);
    game.show();
    const auto original_window = game.winId();
    MM3D::SimpleCheats::ready.store(true);
    bool resumed = false;
    MM3D::DesktopFrontend::OpenGameSettings(&game, MM3D::AndroidMenu::SaveEditor, [&] { resumed = true; });
    app.processEvents();
    auto* settings = game.findChild<QDialog*>(QStringLiteral("EmbeddedSettings"));
    if (!settings || settings->window() != &game || game.winId() != original_window)
        return 1;
    auto* scroll = settings->findChild<QScrollArea*>();
    if (!scroll) return 2;
    const auto actions = scroll->widget()->findChildren<QPushButton*>();
    if (actions.size() != MM3D::SimpleCheats::Count + 1 ||
        scroll->widget()->findChildren<QCheckBox*>().size() != 9)
        return 3;
    for (const auto* action : actions)
        if (action->width() < scroll->viewport()->width() - 80) return 4;
    if (argc == 2 && !settings->grab().save(QString::fromLocal8Bit(argv[1]))) return 5;
    for (auto* tab : settings->findChildren<QPushButton*>(QStringLiteral("TopTab")))
        if (tab->text() == QStringLiteral("Progress")) tab->click();
    auto* rail = settings->findChild<QListWidget*>();
    if (!rail || !rail->currentItem() || rail->currentItem()->text() != QStringLiteral("Overall completion"))
        return 6;
    MM3D::DesktopFrontend::CloseSettings();
    if (!resumed || MM3D::DesktopFrontend::SettingsOpen() || game.winId() != original_window)
        return 7;
    std::puts("In-game Editor and Progress opened in the original host window and returned to it.");
    return 0;
}

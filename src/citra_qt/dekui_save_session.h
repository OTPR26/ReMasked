// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QSaveFile>
#include "mm3d/save_tools.h"

namespace MM3D::DesktopSave {
using namespace SaveTools;
struct LiveAccess {
    bool (*snapshot)(uint8_t*, size_t);
    bool (*apply)(const uint8_t*,const uint8_t*,size_t);
    bool (*position)(int);
};
LiveAccess GuestAccess();
struct Session {
    QDir dir;
    LiveAccess access;
    bool live;
    int slot=0;
    Bytes original,draft;
    QString file() const { return dir.filePath(QStringLiteral("save%1.bin").arg(slot)); }
    bool checkpoint() const { return !live && dir.exists(QStringLiteral("dekui-classic/slot-%1.dkcs").arg(slot)); }
    Bytes readDisk() const {
        QFile f(file());
        if(!f.open(QIODevice::ReadOnly) || f.size()!=0x13618) return {};
        auto data=f.readAll();
        if(data.size()!=0x13618 || !data.startsWith("MJR\x08")) return {};
        Bytes b(data.begin(), data.end());
        if(word(b,0x1a88)!=checksum(b) || word(b,0x13a)<48 || word(b,0x13a)>320) return {};
        return b;
    }
    void load(int n) {
        slot=n;
        if(live) {
            original.resize(LiveSnapshotSize);
            if(access.snapshot(original.data(),original.size())) slot=original.back();
            else original.clear();
        } else original=readDisk();
        draft=original;
    }
    bool writable() const { return !draft.empty() && !checkpoint(); }
    bool bookmark(int n) { return live && access.position(n); }
    Menu::WriteResult edit(std::function<void(Bytes&)> change) {
        if(!writable()) return {"Load a supported file to edit it.",true};
        change(draft);
        if(live) {
            if(!access.apply(original.data(),draft.data(),draft.size())) {
                load(slot); return {"The active file changed. Your edit could not be applied.",true};
            }
            original=draft;
        }
        return {};
    }
    bool commit() {
        if(live || !writable() || draft==original) return false;
        QLockFile lock(file()+QStringLiteral(".edit-lock"));
        if(!lock.tryLock(0)) return false;
        Bytes data=draft;
        put(data,0x1a88,checksum(data));
        QSaveFile out(file());
        if(!out.open(QIODevice::WriteOnly) ||
           out.write(reinterpret_cast<const char*>(data.data()),data.size())!=qint64(data.size()) ||
           checkpoint() || readDisk()!=original || !out.commit()) return false;
        draft=original=std::move(data);
        return true;
    }
};
}

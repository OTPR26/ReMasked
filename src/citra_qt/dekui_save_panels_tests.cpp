// SPDX-License-Identifier: GPL-2.0-or-later
// Supply a File 2 snapshot. Writes are confined to a temporary directory.
#include <QApplication>
#include <QTemporaryDir>
#include <QTimer>
#include <stdexcept>
#include "citra_qt/dekui_save_panels.h"

using namespace MM3D::DesktopSave;
static void require(bool ok,const char* what) {if(!ok) throw std::runtime_error(what);}
static Bytes guest;
static bool snapshot(uint8_t* data,size_t size) {
    if(size!=guest.size()) return false;
    std::copy(guest.begin(),guest.end(),data);return true;
}
static bool apply(const uint8_t* base,const uint8_t* edited,size_t size) {
    if(size!=guest.size() || !std::equal(guest.begin(),guest.end(),base)) return false;
    guest.assign(edited,edited+size);return true;
}
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    if(argc!=2) return 2;
    QTemporaryDir temp;QDir dir(temp.path());
    require(temp.isValid() && QFile::copy(QString::fromLocal8Bit(argv[1]),dir.filePath(QStringLiteral("save1.bin"))),"fixture");
    QWidget window; auto box=new QVBoxLayout(&window);
    LiveAccess access{snapshot,apply,[](int){return false;}};
    Panels idle(dir,false,access,&window,[]{return true;});
    idle.save->load(1);
    require(!idle.save->original.empty(),"File 2 CRC or region");
    // Classic checkpoints stay protected in the launcher. A live session can edit guest memory.
    guest.assign(idle.save->original.begin(),idle.save->original.begin()+0x1214);guest.push_back(1);
    Panels live(dir,true,access,&window,[]{return false;});
    require(live.save->slot==1,"active slot");
    auto draw=[&](Panels& p,bool editor,QString section) {
        while(auto item=box->takeAt(0)){delete item->widget();delete item;}
        p.draw(editor,section,box,QPixmap{},[]{});
    };
    auto fire=[&]{
        for(auto* c:window.findChildren<QCheckBox*>()) if(c->text()==QStringLiteral("Fire Arrow")) return c;
        throw std::runtime_error("missing inventory switch");
    };
    draw(live,true,QStringLiteral("Inventory & bottles"));
    require(fire()->isChecked(),"this fixture needs Fire Arrow");
    fire()->click();
    draw(live,false,QStringLiteral("Inventory"));
    auto* bar=window.findChild<QProgressBar*>();require(bar && bar->maximum()==15,"inventory meter");
    int missing=bar->value();bool found=false;
    for(auto* card:window.findChildren<QWidget*>(QStringLiteral("TrackerRow"))) {
        QStringList labels;for(auto* l:card->findChildren<QLabel*>()) labels<<l->text();
        if(labels.contains(QStringLiteral("Fire Arrow"))) found=labels.contains(QStringLiteral("MISSING"));
    }
    require(found,"missing arrow");
    draw(live,true,QStringLiteral("Inventory & bottles"));fire()->click();
    draw(live,false,QStringLiteral("Inventory"));require(window.findChild<QProgressBar*>()->value()==missing+1,"restored count");
    draw(live,false,QStringLiteral("Masks"));require(window.findChildren<QWidget*>(QStringLiteral("TrackerRow")).size()==24,"full mask list");
    draw(idle,true,QStringLiteral("Inventory & bottles"));fire()->click();
    auto baseline=idle.save->readDisk();
    auto overwrite=[&](bool accept) {
        draw(idle,true,QStringLiteral("Save file"));
        QTimer::singleShot(0,[accept]{
            auto* prompt=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            require(prompt && prompt->defaultButton()==prompt->button(QMessageBox::Cancel),"safe default");
            if(!accept) prompt->reject();
            else for(auto* button:prompt->buttons()) if(prompt->buttonRole(button)==QMessageBox::DestructiveRole){button->click();break;}
        });
        for(auto* b:window.findChildren<QPushButton*>()) if(b->text()==QStringLiteral("Apply changes")) {b->click();return;}
        throw std::runtime_error("missing Apply");
    };
    overwrite(false);require(idle.save->readDisk()==baseline,"cancel changed file");
    overwrite(true);require(idle.save->readDisk()==idle.save->draft && idle.save->draft!=baseline,"overwrite/CRC");
    printf("File 2 inventory %d -> %d -> %d, 24 masks, cancel preserved bytes, confirmed overwrite passed CRC.\n",missing+1,missing,missing+1);
}

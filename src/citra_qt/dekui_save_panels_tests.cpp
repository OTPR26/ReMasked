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
    guest.assign(idle.save->original.begin(),idle.save->original.begin()+LiveSize);guest.push_back(1);
    Panels live(dir,true,access,&window,[]{return false;});
    require(live.save->slot==1,"active slot");
    for(const std::string& bad:{std::string(""),std::string(" "),std::string("123456789"),std::string("a\0b",3),std::string("\xf0\x9f\x98\x80")})
        require(!validPlayerName(bad),"invalid player name");
    for(const std::string& bad:{std::string("1234"),std::string("123456"),std::string("11234"),std::string("01234"),std::string("abcde")})
        require(!validBombersCode(bad),"invalid bombers code");
    const std::string savedName=playerName(live.save->draft);
    require(!savedName.empty(),"player name read");
    require(!live.save->edit([](Bytes& b){require(setPlayerName(b,"T\xc3\xa9rmina8"),"utf8 name");}).Error,"live utf8 name");
    require(playerName(live.save->draft)=="T\xc3\xa9rmina8" && playerName(guest)=="T\xc3\xa9rmina8","live utf8 roundtrip");
    require(!live.save->edit([](Bytes& b){require(setPlayerName(b,"Z"),"short name");}).Error,"live short name");
    for(int i=NameOffset+2;i<NameOffset+NameLength*2;++i) require(guest[i]==0,"name zero padding");
    require(!live.save->edit([&](Bytes& b){require(setPlayerName(b,savedName),"restore name");}).Error,"restore name");
    const std::string savedCode=bombersCode(live.save->draft);
    if(!savedCode.empty()) {
        const std::string nextCode=savedCode=="54321"?"12345":"54321";
        require(!live.save->edit([&](Bytes& b){require(setBombersCode(b,nextCode),"set bombers");}).Error,"live bombers");
        require(bombersCode(guest)==nextCode,"live bombers roundtrip");
        require(!live.save->edit([&](Bytes& b){require(setBombersCode(b,savedCode),"restore bombers");}).Error,"restore bombers");
    }
    auto draw=[&](Panels& p,bool editor,QString section) {
        while(auto item=box->takeAt(0)){delete item->widget();delete item;}
        p.draw(editor,section,box,QPixmap{},[]{});
    };
    auto fire=[&]{
        for(auto* c:window.findChildren<QCheckBox*>()) if(c->text()==QStringLiteral("Fire Arrow")) return c;
        throw std::runtime_error("missing inventory switch");
    };
    draw(live,true,QStringLiteral("Stats & meters"));
    {
        bool hasName=false;
        for(auto* b:window.findChildren<QPushButton*>()) if(b->accessibleName()==QStringLiteral("Player name")) hasName=true;
        require(hasName,"missing player name control");
    }
    draw(live,true,QStringLiteral("Quest & dungeons"));
    {
        bool hasBombers=false;
        for(auto* b:window.findChildren<QPushButton*>()) if(b->accessibleName()==QStringLiteral("Bombers’ code")) hasBombers=true;
        require(hasBombers,"missing bombers code control");
    }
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

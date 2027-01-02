// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "citra_qt/dekui_setting_rows.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>
#include "citra_qt/dekui_save_session.h"

namespace MM3D::DesktopSave {
inline QString Text(const std::string& text) { return QString::fromStdString(text); }
class ToggleCard final : public QCheckBox {
public:
    explicit ToggleCard(const QString& label) : QCheckBox(label) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }
    QSize sizeHint() const override { return {150, std::max(46, fontMetrics().height()+22)}; }
    QSize minimumSizeHint() const override { return sizeHint(); }
protected:
    bool hitButton(const QPoint& position) const override { return rect().contains(position); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool contrast = DesktopRows::highContrast(this);
        const QColor ink = !isEnabled() ? QColor("#968aa2") : QColor("#f2eff8");
        p.setPen(QPen(hasFocus() || contrast ? QColor("#dab8ff") : QColor("#402e55"), hasFocus()?2:1));
        p.setBrush(hasFocus() ? QColor("#311b50") : QColor("#151022"));
        p.drawRoundedRect(rect().adjusted(1,1,-1,-1),10,10);
        QRect pill(width()-100,(height()-28)/2,86,28);
        p.setBrush(QColor("#0a0712"));
        p.drawRoundedRect(pill,7,7);
        QRect half=pill.adjusted(2,2,-2,-2);
        half.setWidth(half.width()/2);
        p.setPen(Qt::NoPen);
        p.setBrush(isChecked()?QColor("#8f4ee6"):QColor("#3b304f"));
        p.drawRoundedRect(half.translated(isChecked()?half.width():0,0),5,5);
        p.setPen(ink);
        const QRect label=rect().adjusted(15,0,-110,0);
        p.drawText(label,Qt::AlignVCenter|Qt::AlignLeft,fontMetrics().elidedText(text(),Qt::ElideRight,label.width()));
        auto f=font();f.setBold(true);f.setPixelSize(12);p.setFont(f);
        for(int i=0;i<2;++i) {
            p.setPen(i==int(isChecked()) || contrast?ink:QColor("#94869f"));
            p.drawText(half.translated(i*half.width(),0),Qt::AlignCenter,i?QStringLiteral("ON"):QStringLiteral("OFF"));
        }
    }
};
class Panels {
public:
    std::shared_ptr<Session> save;
    Menu::Tab editor{"Editor",{}}, progress{"Progress",{}};
    Panels(QDir folder,bool running,LiveAccess access,QWidget* parent,std::function<bool()> idle) {
        save=std::make_shared<Session>(Session{folder,access,running});
        save->load(0);
        auto confirm=[this,parent,idle] {
            const auto name=QStringLiteral("File %1").arg(save->slot+1);
            QMessageBox question(QMessageBox::Warning,QStringLiteral("Save editor"),
                QStringLiteral("Overwrite %1 with these edits?").arg(name),QMessageBox::Cancel,parent);
            auto* overwrite=question.addButton(QStringLiteral("Overwrite ")+name,QMessageBox::DestructiveRole);
            question.setProperty("dekuiMenu",true);
            question.setDefaultButton(QMessageBox::Cancel);
            question.exec();
            if(question.clickedButton()==overwrite && (!idle() || !save->commit()))
                QMessageBox::warning(parent,QStringLiteral("Save editor"),QStringLiteral("The save changed or is unavailable. Reopen the Editor before applying changes."));
        };
        auto promptText=[this,parent](TextPrompt prompt) {
            QDialog dialog(parent);
            dialog.setWindowTitle(Text(prompt.title));
            dialog.setProperty("dekuiMenu",true);
            auto* layout=new QVBoxLayout(&dialog);
            auto* hintLabel=new QLabel(Text(prompt.hint),&dialog);
            hintLabel->setWordWrap(true);
            layout->addWidget(hintLabel);
            auto* input=new QLineEdit(Text(prompt.current),&dialog);
            input->setMaxLength(prompt.digits_only ? 5 : NameLength);
            input->selectAll();
            layout->addWidget(input);
            auto* errorLabel=new QLabel(&dialog);
            errorLabel->setWordWrap(true);
            errorLabel->setStyleSheet(QStringLiteral("color:#ff8a8a;"));
            errorLabel->hide();
            layout->addWidget(errorLabel);
            auto* buttons=new QDialogButtonBox(QDialogButtonBox::Cancel,&dialog);
            auto* ok=buttons->addButton(save->live ? QStringLiteral("Apply") : QStringLiteral("Done"),QDialogButtonBox::AcceptRole);
            ok->setDefault(true);
            layout->addWidget(buttons);
            QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
            QObject::connect(ok,&QPushButton::clicked,&dialog,[&] {
                const std::string next=input->text().toStdString();
                if(!prompt.validate(next)) {
                    errorLabel->setText(Text(prompt.hint));
                    errorLabel->show();
                    input->setFocus();
                    return;
                }
                const auto result=prompt.commit(next);
                if(result.Error) {
                    errorLabel->setText(Text(result.Message));
                    errorLabel->show();
                    return;
                }
                dialog.accept();
            });
            input->setFocus();
            dialog.exec();
        };
        populate(editor,progress,save,confirm,idle,promptText);
        // The four temples are subsections of Quest & dungeons on the Odin.
        Menu::Tab grouped{"Editor",{}};
        for(auto& row:editor.Rows) {
            bool temple=std::find_if(std::begin(temples),std::end(temples),[&](auto t){return t==row.Key;})!=std::end(temples);
            if(row.Kind==Menu::RowKind::Heading && !temple) {
                Menu::Row group; group.Kind=Menu::RowKind::Action;group.Key=row.Key;
                grouped.Rows.push_back(std::move(group));
            } else grouped.Rows.back().Children.push_back(std::move(row));
        }
        editor=std::move(grouped);
    }
    const Menu::Tab& tab(bool editing) const {return editing?editor:progress;}
    static void note(QVBoxLayout* box,const QString& text) {
        auto* label=new QLabel(text);label->setWordWrap(true);label->setObjectName(QStringLiteral("Hint"));box->addWidget(label);
    }
    void draw(bool editing,const QString& page,QVBoxLayout* box,const QPixmap& atlas,std::function<void()> refresh) {
        const auto& rows=tab(editing).Rows;
        auto group=std::find_if(rows.begin(),rows.end(),[&](auto& row){return Text(row.Key)==page;});
        if(group==rows.end()) return;
        QWidget* parent=box->parentWidget();
        if(editing) {
            note(box,save->live?QStringLiteral("Editing active File %1. Edits take effect immediately. Save in game to keep them, or quit without saving to discard them. Changing quest items or dungeon progress can affect story events.").arg(save->slot+1):
                QStringLiteral("Applying changes overwrites File %1. Changing quest items or dungeon progress can affect story events.").arg(save->slot+1));
            if(save->checkpoint()) note(box,QStringLiteral("Load this Classic Saving file to edit it in gameplay."));
        }
        if(save->original.empty()) note(box,save->live?QStringLiteral("Load a supported file in gameplay."):QStringLiteral("This file has no supported save."));
        const auto lines=group->Report ? group->Report() : std::vector<Menu::ReportLine>{};
        if(group->ReportMeter && !lines.empty() && lines.front().label==group->Key) {
            const auto [have,total]=group->ReportMeter();
            auto* bar=new QProgressBar;bar->setRange(0,total);bar->setValue(have);
            bar->setAccessibleName(Text(group->Key));
            bar->setAccessibleDescription(Text(lines.front().value));
            bar->setTextVisible(false);bar->setFixedHeight(4);
            bar->setStyleSheet(QStringLiteral("QProgressBar{border:0;background:#30243e;} QProgressBar::chunk{background:#b97df2;}"));
            box->addWidget(bar);
        }
        for(const auto& row:group->Children) {
            if(row.Shown && !row.Shown()) continue;
            const QString name=Text(row.Key);
            bool enabled=!row.Available || row.Available();
            int value=row.Read?row.Read():0;
            auto finish=[parent,refresh](Menu::WriteResult result){
                if(result.Error) QMessageBox::warning(parent,QStringLiteral("Save editor"),Text(result.Message));
                refresh();
            };
            QWidget* control=nullptr;
            switch(row.Kind) {
            case Menu::RowKind::Toggle: {
                auto* check=new ToggleCard(name);check->setChecked(value);
                QObject::connect(check,&QCheckBox::toggled,check,[write=row.Write,finish](bool on){finish(write(on));});
                control=check;break;
            }
            case Menu::RowKind::Number: {
                auto* slider=new QSlider(Qt::Horizontal);slider->setRange(row.Minimum,row.UpperLimit?row.UpperLimit():row.Maximum);
                slider->setSingleStep(row.Step);slider->setValue(value);
                auto display=[format=row.Format](int v){return format?Text(format(v)):QString::number(v);};
                auto* labels=new QHBoxLayout;
                auto* title=new QLabel(name);
                title->setWordWrap(true);
                labels->addWidget(title,1);
                auto* readout=new QLabel(display(value));
                readout->setObjectName(QStringLiteral("SliderValue"));
                labels->addWidget(readout);
                box->addLayout(labels);
                QObject::connect(slider,&QSlider::valueChanged,slider,[=,write=row.Write](int v){
                    readout->setText(display(v)); if(!slider->isSliderDown()) finish(write(v));
                });
                QObject::connect(slider,&QSlider::sliderReleased,slider,[slider,write=row.Write,finish]{finish(write(slider->value()));});
                control=slider;break;
            }
            case Menu::RowKind::Choice: {
                auto* combo=new DesktopRows::Choice(name,box);
                for(int i=0;i<int(row.Choices.size());++i) if(i==value || !row.ChoiceAvailable || row.ChoiceAvailable(i))
                    combo->addItem(Text(row.Choices[i]),i);
                combo->setCurrentIndex(combo->findData(value));
                QObject::connect(combo,qOverload<int>(&QComboBox::activated),combo,[combo,write=row.Write,finish](int i){finish(write(combo->itemData(i).toInt()));});
                control=combo;break;
            }
            case Menu::RowKind::Action: {
                const QString dynamic=row.DynamicText ? Text(row.DynamicText()) : QString{};
                const QString trailing=dynamic.isEmpty() ? QStringLiteral("›") : (dynamic + QStringLiteral("  ›"));
                auto* button=new DesktopRows::Action(name,trailing);
                QObject::connect(button,&QPushButton::clicked,button,[run=row.Activate,finish]{finish(run());});
                control=button;break;
            }
            default: note(box,name+QStringLiteral(" ")+Text(row.Text));continue;
            }
            control->setAccessibleName(name);control->setEnabled(enabled);box->addWidget(control);
        }
        if(!group->Report) return;
        for(const auto& line:lines) {
            if(group->ReportMeter && line.label==group->Key) continue;
            auto* card=new QWidget;card->setMinimumHeight(44);card->setFocusPolicy(Qt::StrongFocus);card->setObjectName(QStringLiteral("TrackerRow"));
            auto* stack=new QHBoxLayout(card);stack->setContentsMargins(10,6,10,6);stack->setSpacing(8);
            if(line.tile>=0 && !atlas.isNull()) {
                auto* art=new QLabel;
                art->setPixmap(atlas.copy(line.tile%12*42,line.tile/12*42,42,42).scaled(22,22,Qt::KeepAspectRatio,Qt::SmoothTransformation));
                stack->addWidget(art);
            }
            auto* label=new QLabel(Text(line.label));label->setWordWrap(true);
            stack->addWidget(label,1);stack->addWidget(new QLabel(Text(line.value)));box->addWidget(card);
        }
    }
};
}

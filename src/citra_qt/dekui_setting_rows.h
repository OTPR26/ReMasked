// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QComboBox>
#include <QKeyEvent>
#include <QApplication>
#include <QScrollArea>
#include <QScrollBar>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QStyleOptionComboBox>
#include <QStyleOptionButton>
#include <QStyle>

namespace MM3D::DesktopRows {
// These controls retain Qt's keyboard and accessibility interfaces while using
// the Odin's full-width action cards and inline choice list.
inline bool highContrast(const QWidget* widget) {
    for (; widget; widget=widget->parentWidget())
        if (widget->property("highContrast").toBool()) return true;
    return false;
}
class Action : public QPushButton {
public:
    explicit Action(const QString& name, const QString& trailing=QStringLiteral("›"))
        : QPushButton(name) {
        setAutoDefault(false);
        // Use the complete painted card as the layout item on macOS, including
        // the region the native push-button style reserves for its focus ring.
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
        setAttribute(Qt::WA_MacShowFocusRect, false);
        setAccessibleName(name);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);
        auto* line=new QHBoxLayout(this);
        line->setContentsMargins(16,8,16,8);
        auto* title=new QLabel(name,this);
        title->setWordWrap(true);
        title->setAttribute(Qt::WA_TransparentForMouseEvents);
        line->addWidget(title,1);
        auto* hint=new QLabel(trailing,this);
        hint->setObjectName(QStringLiteral("Hint"));
        hint->setAttribute(Qt::WA_TransparentForMouseEvents);
        line->addWidget(hint);
        setMinimumHeight(46);
    }
    QSize sizeHint() const override { return layout()->sizeHint().expandedTo({100,46}); }
    int heightForWidth(int w) const override { return std::max(46,layout()->heightForWidth(w)); }
protected:
    void paintEvent(QPaintEvent*) override {
        QStyleOptionButton option;
        initStyleOption(&option);
        option.text.clear();
        QPainter painter(this);
        style()->drawControl(QStyle::CE_PushButton,&option,&painter,this);
    }
};
class Choice : public QComboBox {
    QPointer<QScrollArea> options;
    QString label;

    QWidget* host() const {
        QWidget* parent = parentWidget();
        while (parent && !parent->property("dekuiMenu").toBool() && parent->parentWidget())
            parent = parent->parentWidget();
        return parent;
    }
public:
    Choice(const QString& name,QVBoxLayout* box) : QComboBox(box->parentWidget()),label(name) {
        setAccessibleName(name);setMinimumHeight(46);
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
        setAttribute(Qt::WA_MacShowFocusRect, false);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    }
    ~Choice() override { if (options) delete options.data(); }
    QSize minimumSizeHint() const override { return {120,46}; }
    void showPopup() override {
        if(options){hidePopup();return;}
        auto* panel=host();
        if(!panel || !count()) return;
        for (auto* combo : panel->findChildren<QComboBox*>())
            if (auto* choice = dynamic_cast<Choice*>(combo); choice && choice->options)
                choice->hidePopup();
        options=new QScrollArea(panel);
        options->setObjectName(QStringLiteral("ChoiceList"));
        options->setAttribute(Qt::WA_MacShowFocusRect,false);
        options->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        options->setWidgetResizable(true);
        options->setStyleSheet(QStringLiteral(
            "QScrollArea#ChoiceList{background:#171124;border:1px solid #513969;border-radius:12px;}"
            "QWidget#ChoiceRows{background:#171124;}"
            "QPushButton#ChoiceOption{background:transparent;border:1px solid transparent;border-radius:8px;}"
            "QPushButton#ChoiceOption[chosen=true]{background:#311b50;border:1px solid #b97df2;}"
            "QPushButton#ChoiceOption:focus,QPushButton#ChoiceOption:hover{background:#42226b;border:2px solid #dab8ff;}"));
        auto* list=new QWidget;
        list->setObjectName(QStringLiteral("ChoiceRows"));
        auto* rows=new QVBoxLayout(list);
        rows->setContentsMargins(8,8,8,8);rows->setSpacing(8);
        rows->setSizeConstraint(QLayout::SetMinimumSize);
        QPushButton* current=nullptr;
        for(int i=0;i<count();++i){
            auto* button=new Action(itemText(i),i==currentIndex()?QStringLiteral("✓"):QString{});
            button->setObjectName(QStringLiteral("ChoiceOption"));
            button->setProperty("chosen",i==currentIndex());
            rows->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,i]{hidePopup();setCurrentIndex(i);Q_EMIT activated(i);});
            if(i==currentIndex())current=button;
        }
        options->setWidget(list);
        const QPoint anchor=mapTo(panel,QPoint(0,0));
        const int below=panel->height()-anchor.y()-height()-8;
        const int above=anchor.y()-8;
        const int desired=rows->sizeHint().height()+4;
        const bool opensBelow=desired<=below || below>=above;
        const int extent=std::clamp(desired,1,std::max(1,opensBelow?below:above));
        options->setGeometry(anchor.x(),opensBelow?anchor.y()+height()+4:anchor.y()-extent-4,width(),extent);
        options->show();options->raise();
        if(current){current->setFocus();options->ensureWidgetVisible(current);}
        qApp->installEventFilter(this);
    }
    void hidePopup() override {
        if(!options)return;
        qApp->removeEventFilter(this);
        options->hide();options->deleteLater();options.clear();
        if(isVisible())setFocus();
    }
    bool containsOption(QWidget* widget) const {return options && options->isAncestorOf(widget);}
    bool navigate(QWidget* target,int key) {
        if(!containsOption(target))return false;
        if(key==Qt::Key_Escape || key==Qt::Key_Left){hidePopup();return true;}
        auto buttons=options->findChildren<QPushButton*>(QStringLiteral("ChoiceOption"));
        int index=buttons.indexOf(qobject_cast<QPushButton*>(target));
        if(index<0)return false;
        if(key==Qt::Key_Return || key==Qt::Key_Enter){buttons[index]->click();return true;}
        if(key!=Qt::Key_Up && key!=Qt::Key_Down)return false;
        index=std::clamp(index+(key==Qt::Key_Up?-1:1),0,int(buttons.size())-1);
        buttons[index]->setFocus();options->ensureWidgetVisible(buttons[index]);return true;
    }
protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter || event->key()==Qt::Key_Space) {
            showPopup();
            event->accept();
            return;
        }
        QComboBox::keyPressEvent(event);
    }
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(options) {
            auto* target=qobject_cast<QWidget*>(watched);
            if(event->type()==QEvent::KeyPress && navigate(target,static_cast<QKeyEvent*>(event)->key()))return true;
            if((event->type()==QEvent::MouseButtonPress && target && target!=this &&
                target!=options && !containsOption(target)) ||
               ((watched==this || watched==host()) && (event->type()==QEvent::Hide || event->type()==QEvent::Resize)))
                hidePopup();
        }
        return QComboBox::eventFilter(watched,event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(highContrast(this) ? QColor(Qt::white) :
                      hasFocus() ? QColor("#dab8ff") : QColor("#402e55"), hasFocus()?2:1));
        p.setBrush(hasFocus() ? QColor("#311b50") : QColor("#151022"));
        p.drawRoundedRect(rect().adjusted(1,1,-1,-1),10,10);
        const QRect left=rect().adjusted(14,0,-14,0);
        const int split=left.width()/2;
        p.setPen(QColor("#f2eff8"));p.drawText(left.adjusted(0,0,-split,0),Qt::AlignVCenter|Qt::AlignLeft,fontMetrics().elidedText(label,Qt::ElideRight,split));
        p.setPen(QColor("#c998ff"));p.drawText(left.adjusted(split,0,0,0),Qt::AlignVCenter|Qt::AlignRight,fontMetrics().elidedText(currentText(),Qt::ElideRight,split-18)+QStringLiteral("  ▾"));
    }
};
}

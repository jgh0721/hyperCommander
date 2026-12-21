#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScrollBar>

namespace hc::search
{
    using namespace settingsUi;

    namespace
    {
        QString label(int Row,int Column)
        {
            const auto& Command = Commands()[Row];
            return Command.ids_.size()==1 ? Command.label_ : Command.label_.split(" · ").value(Column);
        }

        const auto DefaultKeys = defaults::search::Settings()["keys"].toObject();
    }

    void SettingsDialog::keysPage(QWidget* Page)
    {
        keySearch_ = Find(Page,"findKey",tr("명령이나 키로 찾기"),{0,104,360,32});
        auto* Change = Button(Page,"changeKey",tr("바꾸기"),{684,104,79,32});
        auto* Reset = Button(Page,"resetKeys",tr("기본값으로"),{771,104,109,32});
        keys_ = Table(Page,"keyTable",{0,152,880,322},{tr("명령"),tr("키"),tr("범위")},{404,263,211});
        keys_->setRowCount(Commands().size());
        keys_->installEventFilter(this);
        keys_->viewport()->installEventFilter(this);
        Label(Page,tr("HC 에서 이 창을 여는 Alt+F7 은 HC 설정 › 키보드에서 바꿉니다."),{0,490,880,16},12,T::Fg3);
        keyCard_ = Card(Page,"editKey",{},{0,522,880,146});
        keyCard_->hide();
        Label(keyCard_,tr("지금"),{609,1,32,40},12,T::Fg3)->setObjectName("keyNow");
        Label(keyCard_,{},{709,1,154,40},12,T::Fg3)->setObjectName("keyDefault");
        Field(keyCard_,57,tr("누른 키"));
        auto* FieldBox = new Strip(keyCard_,"captureField",32,[](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            frame(P,R,C[T::Surface],C[T::BtnLine]);
        });
        FieldBox->setGeometry(193,57,260,32);
        capture_ = new fm::ui::KeyCaptureEdit(FieldBox);
        capture_->setObjectName("capture");
        capture_->setGeometry(16,0,228,32);
        capture_->setCaption(tr("누른 키 · Esc로 취소"));
        auto* Record = Button(keyCard_,"record",tr("키 누르기(K)"),{461,57,117,32});
        auto* Assign = Button(keyCard_,"assign",tr("지정(G)"),{586,57,84,32},BarButton::Primary);
        auto* Clear = Button(keyCard_,"unset",tr("이 명령의 키 해제"),{678,57,155,32});
        auto* Take = Button(keyCard_,"take",tr("충돌 명령에서 가져와 재지정(O)"),{193,145,191,24});
        auto* Warning = new Strip(keyCard_,"conflictWarning",16,[](QPainter& P,const Colors& C,QRect R){
            P.fillRect(R,C[T::Surface]);
            paintGlyph(&P,G::Warning,R,C[T::Danger]);
        });
        Warning->setGeometry(193,99,16,16);
        Label(keyCard_,{}, {217,97,646,40},14,T::Danger)->setObjectName("conflict");
        Label(keyCard_,tr("명령을 선택하고 키 누르기를 실행하세요. Esc로 입력을 취소합니다. 지정한 키는 적용 · 확인 전까지 초안입니다."),
            {193,97,670,32},12,T::Fg3)->setObjectName("keyHint");
        Record->setShortcut(QKeySequence("Alt+K"));
        Assign->setShortcut(QKeySequence("Alt+G"));
        connect(Record,&QAbstractButton::clicked,this,[this]{ keyChanged({}); capture_->startCapture(); });
        connect(Assign,&QAbstractButton::clicked,this,[this]{ assign(pending_,false); });
        connect(Clear,&QAbstractButton::clicked,this,[this]{ assign({},false); });
        connect(Take,&QAbstractButton::clicked,this,[this]{ assign(pending_,true); });
        connect(capture_,&fm::ui::KeyCaptureEdit::captured,this,&SettingsDialog::keyChanged);
        connect(capture_,&fm::ui::KeyCaptureEdit::cleared,this,[this]{ assign({},false); });
        connect(capture_,&fm::ui::KeyCaptureEdit::cancelled,this,[this] {
            if (page("keys")["global"].toString().isEmpty())
                pages_["general"]->findChild<QCheckBox*>("globalEnabled")->setChecked(false);
            keyChanged({});
            keyCard_->hide();
            pages_["keys"]->setFixedHeight(704);
            keys_->setFocus();
        });
        connect(Change,&QAbstractButton::clicked,this,[this]{ editKey(keys_->currentRow(),keyColumn_); });
        connect(keys_,&QTableWidget::cellDoubleClicked,this,[this](int Row){ editKey(Row,keyColumn_); });
        connect(Reset,&QAbstractButton::clicked,this,[this]{
            draft_.pages_["keys"] = DefaultKeys;
            keyChanged({});
            keyCard_->hide();
            pages_["keys"]->setFixedHeight(704);
            refreshKeys();
            updateGeneral();
        });
        connect(keySearch_,&QLineEdit::textChanged,this,&SettingsDialog::refreshKeys);
        connect(keys_,&QTableWidget::currentCellChanged,this,[this](int Row,int,int Old){
            if (Row!=Old) keyColumn_ = 0;
        });
        keys_->setCurrentCell(1,0);
        refreshKeys();
    }

    void SettingsDialog::refreshKeys()
    {
        const auto Values = page("keys");
        int First = -1;
        for (int I=0;I<Commands().size();++I) {
            const auto& Row = Commands()[I];
            QStringList Names;
            for (const auto& Id : Row.ids_) Names << PrettyKey(Values[Id].toString());
            const bool Hidden = !(Row.label_+" "+Names.join(" ")+" "+Row.scope_).contains(keySearch_->text().trimmed(),Qt::CaseInsensitive);
            keys_->setRowHidden(I,Hidden);
            if (!Hidden && First<0) First = I;
            Cell(keys_,I,0,Row.label_);
            Cell(keys_,I,1,{});
            keys_->item(I,1)->setToolTip(Names.join(" · "));
            keys_->setCellWidget(I,1,Chips(keys_,Names));
            Cell(keys_,I,2,I==0 && Values["global"]==DefaultKeys["global"] ? tr("전역 · 기본값") : Row.scope_,T::Fg2);
        }
        if (First<0 || keys_->isRowHidden(keys_->currentRow()) || keys_->currentRow()<0) keys_->setCurrentCell(First,0);
        pages_["keys"]->findChild<QWidget*>("changeKey")->setEnabled(First>=0);
    }

    void SettingsDialog::editKey(int Row,int Column)
    {
        if (Row<0 || Row>=Commands().size()) return;
        command_ = Row;
        keys_->setCurrentCell(Row,0);
        editing_ = std::clamp(Column,0,int(Commands()[Row].ids_.size())-1);
        const auto& Id = Commands()[Row].ids_[editing_];
        keyCard_->findChild<QLabel*>("editKey.title")->setText(tr("키 바꾸기 — %1").arg(label(Row,editing_)));
        auto* Default = keyCard_->findChild<QLabel*>("keyDefault");
        const auto Description = tr("기본값 %1 · 범위 %2").arg(PrettyKey(DefaultKeys[Id].toString()),Commands()[Row].scope_);
        const auto Width = Default->fontMetrics().horizontalAdvance(Description)+2;
        Default->setGeometry(863-Width,1,Width,40);
        Default->setText(Description);
        delete keyCard_->findChild<QWidget*>("now");
        auto* Now = Chips(keyCard_,{PrettyKey(page("keys")[Id].toString())});
        Now->setObjectName("now");
        const auto W = fm::ui::keyCapSize(Now->accessibleName()).width()+16;
        Now->setGeometry(Default->x()-6-W,1,W,40);
        keyCard_->findChild<QLabel*>("keyNow")->move(Now->x()-21,1);
        Now->show();
        pages_["keys"]->setFixedHeight(832);
        keyCard_->show();
        keyChanged({});
        scroll_->verticalScrollBar()->setValue(128);
        capture_->startCapture();
    }

    void SettingsDialog::keyChanged(QKeySequence Sequence)
    {
        capture_->stopCapture();
        capture_->setPending(Sequence);
        pending_ = Sequence.toString(QKeySequence::PortableText).replace("Return","Enter");
        conflict_.clear();
        auto* Error = keyCard_->findChild<QLabel*>("conflict");
        const auto Values = page("keys");
        const auto Id = Commands()[command_].ids_[editing_];
        if (!pending_.isEmpty()) for (int I=0;I<Commands().size();++I) {
            const auto& Names = Commands()[I].ids_;
            for (int J=0;J<Names.size();++J) {
                if (Names[J]==Id || QKeySequence(Values[Names[J]].toString())!=QKeySequence(pending_)) continue;
                conflict_ = Names[J];
                Error->setText(tr("%1은(는) 같은 입력 범위의 ‘%2’에서 사용 중입니다. 재지정하면 기존 명령에서 이 키가 해제됩니다.").arg(PrettyKey(pending_),label(I,J)));
            }
        }
        const bool Conflict = !conflict_.isEmpty();
        Error->setVisible(Conflict);
        keyCard_->findChild<QWidget*>("conflictWarning")->setVisible(Conflict);
        keyCard_->resize(880,Conflict ? 226 : 146);
        auto* Take = keyCard_->findChild<QAbstractButton*>("take");
        Take->setVisible(Conflict);
        Take->setShortcut(Conflict ? QKeySequence("Alt+O") : QKeySequence());
        findChild<QAbstractButton*>("ok")->setShortcut(Conflict && current_=="keys" ? QKeySequence() : QKeySequence("Alt+O"));
        capture_->setCaption(pending_.isEmpty() ? tr("누른 키 · Esc로 취소") : QString());
        keyCard_->findChild<QWidget*>("assign")->setEnabled(!pending_.isEmpty());
        keyCard_->findChild<QWidget*>("keyHint")->move(193,Conflict ? 177 : 97);
        auto* Record = keyCard_->findChild<QWidget*>("record");
        Record->setProperty("active",pending_.isEmpty());
        Record->update();
    }

    void SettingsDialog::assign(QString Sequence,bool Take)
    {
        if (!conflict_.isEmpty() && !Sequence.isEmpty() && !Take) {
            keyCard_->findChild<QWidget*>("take")->setFocus();
            return;
        }
        const auto Id = Commands()[command_].ids_[editing_];
        if (Take && !conflict_.isEmpty()) set("keys",conflict_,"");
        set("keys",Id,Sequence);
        if (Id=="global" || (Take && conflict_=="global"))
            pages_["general"]->findChild<QCheckBox*>("globalEnabled")->setChecked(!page("keys")["global"].toString().isEmpty());
        keyChanged({});
        keyCard_->hide();
        pages_["keys"]->setFixedHeight(704);
        refreshKeys();
        updateGeneral();
        keys_->setFocus();
    }
}

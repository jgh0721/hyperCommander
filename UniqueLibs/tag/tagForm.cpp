#include "stdafx.h"
#include "tagForm.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmwidgets/Button.h>
#include <fmwidgets/StarRating.h>
#include <QComboBox>
#include <fmwidgets/Label.h>
#include <fmwidgets/Menu.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/StylePaint.h>
#include "tagFont.hpp"
#include <fmstyle/ThemeManager.h>
#include <QGridLayout>
#include <QApplication>
#include <QLineEdit>
#include <QScrollArea>
#include <QToolTip>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagForm, "hc.tag.tagForm")

namespace hc::tag
{
    using namespace fm::ui;

    TagForm::TagForm(TagGridModel* Model,bool Vertical,QWidget* Parent)
        : QWidget(Parent), model_(Model), vertical_(Vertical)
    {
        setObjectName("tagForm");
        auto* Root=new QVBoxLayout(this);
        Root->setContentsMargins(9,7,9,7);
        Root->setSpacing(5);
        unsupported_=new Label({},Label::Summary);
        unsupported_->setObjectName("tagUnsupported");
        unsupported_->setAlignment(Qt::AlignCenter);
        unsupported_->setTextFormat(Qt::PlainText);
        unsupported_->setWordWrap(true);
        Root->addWidget(unsupported_,1);
        auto* Container=new QWidget;
        auto* Body=new QBoxLayout(Vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight,Container);
        Body->setContentsMargins(0,0,0,0);
        Body->setSpacing(12);
        auto* Picture=new QWidget;
        auto* Art=new QBoxLayout(Vertical ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom,Picture);
        Art->setContentsMargins(0,0,0,0);
        cover_=new Button(tr("표지 추가…"));
        cover_->setObjectName("tagCover");
        const int Size=Vertical ? 128 : 112;
        cover_->setFixedSize(Size,Size);
        cover_->setIconSize({Size-4,Size-4});
        caption_=new Label(tr("아트워크"),Label::Meta);
        caption_->setWordWrap(true);
        Art->addWidget(cover_);
        if (Vertical) {
            auto* Info=new QVBoxLayout;
            Info->addStretch();
            Info->addWidget(caption_);
            artLinks_=new QWidget;
            auto* Links=new QHBoxLayout(artLinks_);
            Links->setContentsMargins(0,0,0,0);
            auto* Replace=new Button(tr("바꾸기…"));
            auto* Extract=new Button(tr("추출"));
            for (auto* B : {Replace,Extract}) { B->setRole(Button::Link); B->setCompact(true); }
            Links->addWidget(Replace);
            Links->addWidget(new Label("·",Label::Meta));
            Links->addWidget(Extract);
            connect(Replace,&Button::clicked,this,&TagForm::replaceCover);
            connect(Extract,&Button::clicked,this,&TagForm::extract);
            Info->addWidget(artLinks_);
            artLinks_->hide();
            Art->addLayout(Info);
        } else Art->addWidget(caption_);
        Art->addStretch();
        connect(cover_,&Button::clicked,this,&TagForm::artMenu);
        Body->addWidget(Picture);
        inputs_=new QGridLayout;
        inputs_->setSpacing(5);
        inputs_->setAlignment(Qt::AlignTop);
        Body->addLayout(inputs_,1);
        if (Vertical && Parent && Parent->objectName()=="tagDetailPages") {
            auto* Custom=new Button(tr("+ 사용자 정의 필드 (MOOD, REPLAYGAIN_* …)"));
            Custom->setObjectName("tagCustom");
            Custom->setCompact(true);
            Custom->setRole(Button::Link);
            Body->addWidget(Custom,0,Qt::AlignLeft);
            connect(Custom,&Button::clicked,this,&TagForm::addRaw);
        }
        auto* Scroll=new QScrollArea;
        scroll_=Scroll;
        Scroll->setFrameShape(QFrame::NoFrame);
        Scroll->setWidgetResizable(true);
        Scroll->setWidget(Container);
        Scroll->setMinimumHeight(100);
        Root->addWidget(Scroll,1);
        auto* Actions=new QHBoxLayout;
        more_=new Button(tr("필드 더 보기 ▾"));
        more_->setRole(Button::Link);
        notice_=new Label({},Label::Summary);
        notice_->setObjectName("tagPending");
        notice_->setElideMode(Qt::ElideRight);
        revert_=new Button(tr("되돌리기"));
        save_=new Button(tr("저장"));
        save_->setObjectName("tagSave");
        revert_->setObjectName("tagRevert");
        save_->setRole(Button::Primary);
        if (!Vertical) save_->setKeyHint("Ctrl+S");
        for (auto* B : {more_,revert_,save_}) {
            B->setCompact(true);
            BindScreenFont(B,12.5);
        }
        BindScreenFont(cover_,12.5);
        Actions->addWidget(more_);
        Actions->addWidget(notice_,1);
        Actions->addWidget(revert_);
        Actions->addWidget(save_);
        Root->addLayout(Actions);
        connect(save_,&Button::clicked,this,&TagForm::save);
        connect(revert_,&Button::clicked,this,&TagForm::revert);
        connect(more_,&Button::clicked,this,[this] {
            if (!Valid()) return;
            extended_=!extended_;
            more_->setText(extended_ ? tr("간단히 ▴") : tr("필드 더 보기 ▾"));
            Bind(rows_,true);
        });
        SetDirty(false);
    }

    void TagForm::SetQuickFields(const QStringList& Keys)
    {
        quick_=Keys;
        if (quick_.contains("tag.track")) {
            quick_.removeAll("tag.trackTotal");
            quick_.insert(quick_.indexOf("tag.track")+1,"tag.trackTotal");
        }
        more_->hide();
        cover_->parentWidget()->hide();
        save_->setKeyHint("Enter");
        revert_->setText(tr("닫기"));
        revert_->setShortcut(QKeySequence(Qt::ALT|Qt::Key_C));
        revert_->setKeyHint("Alt+C");
        revert_->setEnabled(true);
    }

    void TagForm::rebuild(const QStringList& Keys)
    {
        if (Keys==keys_) return;
        keys_=Keys;
        edits_.clear();
        labels_.clear();
        rating_=nullptr;
        while (auto* Item=inputs_->takeAt(0)) {
            if (Item->widget()) { Item->widget()->hide(); Item->widget()->deleteLater(); }
            delete Item;
        }
        QHBoxLayout* Track=nullptr;
        int Position=0;
        for (const auto& Key : Keys) {
            const bool Total=Track && Key=="tag.trackTotal";
            const int Row=vertical_ ? Position : Position/2,Col=vertical_ ? 0 : (Position%2)*2;
            if (!Total) ++Position;
            auto* Name=Total ? nullptr : new Label(Caption(Key),Label::FieldLabel);
            if (Name) { inputs_->addWidget(Name,Row,Col); labels_.insert(Key,Name); }
            if (Key=="tag.rating") {
                rating_=new StarRating;
                rating_->setObjectName(Key);
                BindScreenFont(rating_,13);
                rating_->setToolTip(tr("0–5 숫자 키 · Delete 또는 Backspace로 지우기"));
                Name->setBuddy(rating_);
                inputs_->addWidget(rating_,Row,Col+1,Qt::AlignLeft|Qt::AlignVCenter);
                connect(rating_,&StarRating::valueEdited,this,[this,Key](int Value) {
                    edit(Key,QString::number(Value),Value<0);
                });
                continue;
            }
            auto* Edit=new QLineEdit;
            edits_[Key]=Edit;
            Edit->setObjectName(Key);
            BindScreenFont(Edit,12.5,QFont::Normal,26);
            Edit->setMinimumWidth(64);
            if (Name) Name->setBuddy(Edit);
            else Edit->setAccessibleName(Caption(Key));
            if (Definition(Key)->multiple_)
                Edit->setToolTip(tr("여러 값은 %1 기호로 나누세요. 값 안의 구분자 앞에는 역슬래시를 붙이세요.")
                    .arg(QStringLiteral(";,|").at(qBound(0,qApp->property("hc.tag.separator").toInt(),2))));
            if (Key=="tag.photo.taken") Edit->setToolTip("2026-01-01T12:00:00");
            if (Key=="tag.photo.gps") Edit->setToolTip(tr("위도,경도 · 37.5,127.1"));
            Edit->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(Edit,&QLineEdit::customContextMenuRequested,this,[this,Edit,Key](QPoint At) {
                std::unique_ptr<QMenu> Menu(Edit->createStandardContextMenu());
                Menu->addSeparator();
                Menu->addAction(tr("값 비우기"),this,[this,Key]{edit(Key,{},true);});
                Menu->addAction(tr("원래 값 유지"),this,[this,Key] {
                    beginEdit(Key);
                    for (const int I : targets(Key)) {
                        model_->Row(I).pending_.remove(Key);
                        model_->Notify(I);
                    }
                    invalid_.remove(Key);
                    updateField(Key);
                    emit edited();
                });
                Menu->exec(Edit->mapToGlobal(At));
            });
            connect(Edit,&QLineEdit::textEdited,this,[this,Key](const QString& Text){edit(Key,Text,false);});
            connect(Edit,&QLineEdit::editingFinished,this,[this,Key,Edit] {
                if (Edit->text().isEmpty() && !invalid_.contains(Key)) updateField(Key);
            });
            if (Total) {
                Track->addWidget(new Label("/",Label::Meta));
                Track->addWidget(Edit,1);
                continue;
            }
            if (!quick_.isEmpty() && Key=="tag.track") {
                auto* Pair=new QWidget;
                Track=new QHBoxLayout(Pair);
                Track->setContentsMargins(0,0,0,0);
                Track->addWidget(Edit,1);
                inputs_->addWidget(Pair,Row,Col+1);
            } else if (!quick_.isEmpty() && Key=="tag.genre") {
                auto* Combo=new QComboBox;
                Combo->setObjectName("tagQuickGenres");
                Combo->setFont(Edit->font());
                Combo->setEditable(true);
                Combo->setInsertPolicy(QComboBox::NoInsert);
                Combo->setLineEdit(Edit);
                BindScreenFont(Combo,12.5,QFont::Normal,26);
                Combo->addItems(qApp->property("hc.tag.recentGenres").toStringList());
                connect(Combo,&QComboBox::textActivated,this,[this,Key](const QString& Text){edit(Key,Text,false);});
                inputs_->addWidget(Combo,Row,Col+1);
            } else inputs_->addWidget(Edit,Row,Col+1);
            inputs_->setColumnStretch(Col+1,1);
        }
    }

    void TagForm::Bind(const QList<int>& Rows,bool Force)
    {
        if (!Force && Rows==rows_) return;
        if (Rows!=rows_) extra_.clear();
        draft_.clear();
        previous_.clear();
        rows_=Rows;
        invalid_.clear();
        const auto Media=model_->Targets(Rows);
        const bool Unsupported=Media.isEmpty() && !Rows.isEmpty();
        unsupported_->setVisible(Unsupported);
        scroll_->setVisible(!Unsupported);
        more_->setVisible(!Unsupported && quick_.isEmpty());
        if (Unsupported) {
            const auto& R=model_->Row(Rows.front());
            const auto Info=R.Directory() ? tr("폴더") : R.extension_.toUpper();
            unsupported_->setText((R.missing_ ? tr("원본 없음") : tr("태그를 지원하지 않는 형식입니다"))+
                "\n"+R.name_+" · "+Info+"\n"+QDir::toNativeSeparators(R.path_));
        }
        const auto Type=Media.isEmpty() ? Kind::Audio : model_->Row(Media.front()).kind_;
        auto Keys=quick_.isEmpty() ? FormKeys(Type,extended_) : quick_;
        if (quick_.isEmpty()) {
            QSet<Kind> Seen{Type};
            for (int I : Media) {
                const auto K=model_->Row(I).kind_;
                if (Seen.contains(K)) continue;
                Seen.insert(K);
                for (const auto& Key : FormKeys(K,extended_)) if (!Keys.contains(Key)) Keys.append(Key);
            }
        }
        if (!extra_.isEmpty() && !Keys.contains(extra_)) Keys.append(extra_);
        rebuild(Keys);
        for (const auto& Key : keys_) updateField(Key);
        notice_->setText(rows_.isEmpty() ? tr("파일을 선택하세요.") : QString());
        SetDirty(model_->Dirty());
    }

    void TagForm::updateField(const QString& Key)
    {
        auto* E=edits_.value(Key);
        if (!E && !(rating_ && Key=="tag.rating")) return;
        const auto Rows=targets(Key);
        if (auto* Name=labels_.value(Key))
            Name->setText(Caption(Key)+(Rows.size()<rows_.size() ? tr("  %1 / %2개 파일").arg(Rows.size()).arg(rows_.size()) : QString()));
        bool Multiple=false,Enabled=!Rows.isEmpty(),Changed=false;
        Values First;
        for (const int I : Rows) {
            const auto& R=model_->Row(I);
            Enabled &= R.detailed_ && R.original_.state_==meta::ReadState::Hit && !R.original_.truncated_;
            if (I==Rows.first()) First=R.Value(Key);
            else if (First!=R.Value(Key)) Multiple=true;
            Changed|=R.pending_.contains(Key);
        }
        if (!E) {
            rating_->setEnabled(Enabled);
            rating_->setValue(First.isEmpty() || Multiple ? -1 : FieldText(Key,First).toInt());
            rating_->setMixed(Multiple);
            return;
        }
        if (auto* Combo=qobject_cast<QComboBox*>(E->parentWidget())) Combo->setEnabled(Enabled);
        E->setEnabled(Enabled);
        E->setPlaceholderText(Multiple ? tr("<여러 값 유지>") : Changed && First.isEmpty() ? tr("<비움>") : QString());
        E->setText(Multiple ? QString() : FieldText(Key,First));
        auto Font=fm::style::pixelFont(font(),12.5);
        Font.setItalic(Multiple);
        E->setFont(Font);
        auto Palette=palette();
        if (Changed) Palette.setColor(QPalette::Base,fm::style::themeColorsFor(this)[fm::style::Token::AccentSoft]);
        E->setPalette(Palette);
    }

    void TagForm::edit(const QString& Key,const QString& Text,bool Clear)
    {
        beginEdit(Key);
        const auto Rows=targets(Key);
        if (Clear) {
            if (!model_->Apply(Rows,{{Key,{}}})) return;
            updateField(Key);
        } else if (Text.isEmpty()) {
            // An empty draft means keep. Only the explicit clear action removes a field.
            for (int I : Rows) {
                model_->Row(I).pending_.remove(Key);
                model_->Notify(I);
            }
        } else {
            const auto Parsed=ParseField(Key,Text);
            if (!Parsed || !model_->Apply(Rows,{{Key,*Parsed}})) {
                invalid_.insert(Key);
                notice_->setText(tr("%1 입력을 확인하세요.").arg(Caption(Key)));
                emit edited();
                return;
            }
            if (auto* E=edits_.value(Key)) {
                auto Font=E->font();
                Font.setItalic(false);
                E->setFont(Font);
            }
        }
        invalid_.remove(Key);
        if (Valid()) SetDirty(model_->Dirty());
        emit edited();
    }

    void TagForm::DisplayArt(const QImage& Image,const QString& Info,bool Enabled)
    {
        cover_->setEnabled(Enabled);
        cover_->setIcon(QPixmap::fromImage(Image));
        cover_->setText(Image.isNull() ? (Enabled ? tr("표지 추가…") : tr("아트워크")) : QString());
        caption_->setText(Info);
        if (artLinks_) artLinks_->setVisible(Enabled && !Image.isNull());
    }

    QList<int> TagForm::targets(const QString& Key) const
    {
        return model_->Targets(rows_,Kind::All,Key);
    }

    QWidget* TagForm::field(const QString& Key) const
    {
        if (Key=="tag.rating") return rating_;
        return edits_.value(Key);
    }

    QString TagForm::CurrentField() const
    {
        auto* Focus=QApplication::focusWidget();
        return Focus && field(Focus->objectName())==Focus ? Focus->objectName() : QString{};
    }

    bool TagForm::FocusField(const QString& Key)
    {
        if (!field(Key) && Valid() && !targets(Key).isEmpty()) {
            extended_=true;
            more_->setText(tr("간단히 ▴"));
            extra_=Key;
            Bind(rows_,true);
        }
        auto* Input=field(Key);
        if (!Input || !Input->isEnabled()) return false;
        Input->setFocus(Qt::OtherFocusReason);
        if (auto* E=edits_.value(Key)) E->selectAll();
        return true;
    }

    bool TagForm::StepField(int Delta)
    {
        for (int I=int(keys_.indexOf(CurrentField()))+Delta;I>=0 && I<keys_.size();I+=Delta)
            if (FocusField(keys_[I])) return true;
        return false;
    }

    // The form previews edits in the model immediately. Escape must restore
    // each file's own pending value, including an explicit clear.
    void TagForm::beginEdit(const QString& Key)
    {
        if (!quick_.isEmpty() || draft_==Key) return;
        previous_.clear();
        draft_=Key;
        for (int I : targets(Key)) {
            const auto& Pending=model_->Row(I).pending_;
            if (Pending.contains(Key)) previous_.insert(I,Pending.value(Key));
        }
    }

    bool TagForm::CancelField()
    {
        const auto Key=CurrentField();
        if (Key.isEmpty() || Key!=draft_) return false;
        for (int I : targets(Key)) {
            auto& Pending=model_->Row(I).pending_;
            if (previous_.contains(I)) Pending[Key]=previous_.value(I);
            else Pending.remove(Key);
            model_->Notify(I);
        }
        invalid_.remove(Key);
        draft_.clear();
        previous_.clear();
        updateField(Key);
        emit edited();
        return true;
    }

    bool TagForm::ConfirmField()
    {
        if (!Valid()) return false;
        if (!draft_.isEmpty()) updateField(draft_);
        draft_.clear();
        previous_.clear();
        return true;
    }

    void TagForm::FocusFirst()
    {
        for (const auto& Key : keys_) {
            if (Key=="tag.rating" && rating_ && rating_->isEnabled()) { rating_->setFocus(); return; }
            if (auto* E=edits_.value(Key); E && E->isEnabled()) { E->setFocus(); return; }
        }
    }

    void TagForm::SetDirty(bool Dirty)
    {
        if (Valid() && quick_.isEmpty()) {
            const auto Text=Dirty ? model_->ChangeSummary() : tr("변경 없음");
            notice_->setText(Text);
            notice_->setToolTip(Text);
            auto Colors=palette();
            Colors.setColor(QPalette::Window,fm::style::themeColorsFor(this)[fm::style::Token::WarnBg]);
            notice_->setPalette(Colors);
            notice_->setAutoFillBackground(Dirty);
        }
        revert_->setEnabled(!quick_.isEmpty() || Dirty || !Valid());
        save_->setEnabled(Dirty && Valid());
    }
}

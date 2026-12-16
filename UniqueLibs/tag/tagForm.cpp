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
        revert_->setEnabled(true);
    }

    void TagForm::rebuild(const QStringList& Keys)
    {
        if (Keys==keys_) return;
        keys_=Keys;
        edits_.clear();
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
            if (Name) inputs_->addWidget(Name,Row,Col);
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
                    for (const int I : rows_) {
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
        rows_=Rows;
        invalid_.clear();
        auto Type=Rows.isEmpty() ? Kind::Audio : model_->Row(Rows.front()).kind_;
        for (const int I : Rows) if (model_->Row(I).kind_!=Type) Type=Kind::All;
        rebuild(quick_.isEmpty() ? FormKeys(Type,extended_) : quick_);
        for (const auto& Key : keys_) updateField(Key);
        notice_->setText(rows_.isEmpty() ? tr("파일을 선택하세요.") : QString());
        SetDirty(model_->Dirty());
    }

    void TagForm::updateField(const QString& Key)
    {
        auto* E=edits_.value(Key);
        if (!E && !(rating_ && Key=="tag.rating")) return;
        bool Multiple=false,Enabled=!rows_.isEmpty(),Changed=false;
        Values First;
        for (const int I : rows_) {
            const auto& R=model_->Row(I);
            Enabled &= R.detailed_ && R.original_.state_==meta::ReadState::Hit && !R.original_.truncated_ && Supports(R.path_,Key);
            if (I==rows_.first()) First=R.Value(Key);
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
        if (Clear) {
            if (!model_->Apply(rows_,{{Key,{}}})) return;
            updateField(Key);
        } else if (Text.isEmpty()) {
            // An empty draft means keep. Only the explicit clear action removes a field.
            for (int I : rows_) {
                model_->Row(I).pending_.remove(Key);
                model_->Notify(I);
            }
        } else {
            const auto Parsed=ParseField(Key,Text);
            if (!Parsed || !model_->Apply(rows_,{{Key,*Parsed}})) {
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
            const auto Text=Dirty ? model_->Status(int(rows_.size())).section("   ·   ",1,1) : tr("변경 없음");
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

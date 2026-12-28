#include "stdafx.h"
#include "tagForm.hpp"
#include <QCryptographicHash>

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

    // 번호와 전체 수를 한 칸에서 "8 / 9" 로 고치는 필드. 상세 칸에서만 묶는다.
    static QString totalKey(const QString& Key)
    {
        return Key=="tag.track" ? QStringLiteral("tag.trackTotal") : Key=="tag.disc" ? QStringLiteral("tag.discTotal") : QString();
    }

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
        auto* Body=body_=new QBoxLayout(Vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight,Container);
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
        caption_=new ScreenLabel(tr("아트워크"),Label::Meta);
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
            // 상세 칸의 표지 단추. 추출은 표지를 누르면 나오는 메뉴에 있다.
            artButtons_=new QWidget;
            auto* Large=new QHBoxLayout(artButtons_);
            Large->setContentsMargins(0,0,0,0);
            Large->setSpacing(8);
            auto* Change=new Button(tr("바꾸기…"));
            auto* Remove=new Button(tr("빼기"));
            Change->setObjectName("tagCoverReplace");
            Remove->setObjectName("tagCoverRemove");
            Large->addWidget(Change);
            Large->addWidget(Remove);
            Large->addStretch();
            connect(Change,&Button::clicked,this,&TagForm::replaceCover);
            connect(Remove,&Button::clicked,this,&TagForm::removeCover);
            Info->addWidget(artButtons_);
            artButtons_->hide();
            Info->addStretch();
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
            custom_=Custom;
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
        actions_=Actions;
        more_=new Button(tr("필드 더 보기 ▾"));
        more_->setRole(Button::Link);
        notice_=new ScreenLabel(QString(),Label::Summary);
        notice_->setObjectName("tagPending");
        notice_->setElideMode(Qt::ElideRight);
        revert_=new Button(tr("되돌리기"));
        save_=new Button(tr("저장"));
        save_->setObjectName("tagSave");
        revert_->setObjectName("tagRevert");
        save_->setRole(Button::Primary);
        if (!Vertical) save_->setKeyHint("Ctrl+S");
        for (auto* B : {more_,revert_,save_}) B->setCompact(true);
        applyFonts();
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,this,&TagForm::applyFonts);
        Actions->addWidget(more_);
        Actions->addWidget(notice_,1);
        Actions->addWidget(revert_);
        Actions->addWidget(save_);
        Root->addLayout(Actions);
        connect(save_,&Button::clicked,this,&TagForm::save);
        connect(revert_,&Button::clicked,this,&TagForm::revert);
        connect(more_,&Button::clicked,this,[this] {
            if (pane_) emit moreRequested();
            else SetExtended(!extended_);
        });
        SetDirty(false);
    }

    QWidget* TagForm::MoreButton() const { return more_; }

    void TagForm::SetExtended(bool On)
    {
        if (!Valid() || extended_==On) return;
        extended_=On;
        more_->setText(On && !pane_ ? tr("간단히 ▴") : tr("필드 더 보기 ▾"));
        Bind(rows_,true);
    }

    void TagForm::applyFonts()
    {
        const auto Font=fm::style::pixelFont(QApplication::font(),pane_ ? 15 : 12.5);
        for (auto* B : {more_,revert_,save_}) B->setFont(Font);
        cover_->setFont(fm::style::pixelFont(QApplication::font(),12.5));
        if (artButtons_) for (auto* B : artButtons_->findChildren<Button*>()) B->setFont(Font);
        for (auto* L : {caption_,notice_}) L->SetScreenFont(pane_ ? 15 : 0);
    }

    void TagForm::SetPane(bool On)
    {
        if (!vertical_ || pane_==On) return;
        const auto Field=CurrentField();
        const bool Shown=!artLinks_->isHidden() || !artButtons_->isHidden();
        pane_=On;
        layout()->setContentsMargins(On ? 24 : 9,On ? 8 : 7,On ? 24 : 9,On ? 16 : 7);
        layout()->setSpacing(On ? 16 : 5);
        body_->setSpacing(On ? 16 : 12);
        static_cast<QBoxLayout*>(cover_->parentWidget()->layout())->setSpacing(On ? 16 : 6);
        inputs_->setHorizontalSpacing(On ? 16 : 5);
        inputs_->setVerticalSpacing(On ? 8 : 5);
        actions_->setSpacing(On ? 8 : 5);
        // 더 보기는 입력 칸 바로 아래에, 되돌리기와 저장은 칸의 아래쪽 끝에 둔다.
        if (On) body_->insertWidget(body_->indexOf(inputs_)+1,more_,0,Qt::AlignLeft);
        else actions_->insertWidget(0,more_);
        more_->setText(extended_ && !On ? tr("간단히 ▴") : tr("필드 더 보기 ▾"));
        for (auto* B : {more_,revert_,save_}) B->setCompact(!On);
        save_->setKeyHint(On ? "Ctrl+S" : QString());
        for (auto* L : {caption_,notice_}) L->setTextRole(On ? Label::Body : L==caption_ ? Label::Meta : Label::Summary);
        notice_->setTone(On ? Label::Secondary : Label::Default);
        artLinks_->setVisible(Shown && !On);
        artButtons_->setVisible(Shown && On);
        if (custom_) custom_->setVisible(!On);
        applyFonts();
        keys_.clear();
        Bind(rows_,true);
        if (!Field.isEmpty()) FocusField(Field);
    }

    QStringList TagForm::parts(const QString& Key) const
    {
        QStringList Keys{Key};
        if (const auto Total=totalKey(Key); pane_ && !Total.isEmpty()) Keys.append(Total);
        return Keys;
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
            auto* Name=Total ? nullptr : new ScreenLabel(Caption(Key),pane_ ? Label::Body : Label::FieldLabel);
            if (Name) {
                if (pane_) { Name->setTone(Label::Secondary); Name->SetScreenFont(15); }
                inputs_->addWidget(Name,Row,Col,pane_ ? Qt::AlignRight|Qt::AlignVCenter : Qt::Alignment{});
                labels_.insert(Key,Name);
            }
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
            BindScreenFont(Edit,pane_ ? 15 : 12.5,QFont::Normal,pane_ ? 32 : 26);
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
                        for (const auto& Part : parts(Key)) model_->Row(I).pending_.remove(Part);
                        model_->Notify(I);
                    }
                    invalid_.remove(Key);
                    updateField(Key);
                    emit edited();
                });
                Menu->exec(Edit->mapToGlobal(At));
            });
            connect(Edit,&QLineEdit::cursorPositionChanged,this,[this,Key] {
                if (Key==draft_ || invalid_.contains(Key)) emit caretChanged();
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
        if (pane_) for (const auto& Key : {QStringLiteral("tag.track"),QStringLiteral("tag.disc")})
            if (Keys.contains(Key)) Keys.removeAll(totalKey(Key));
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
        const auto Total=parts(Key).value(1);
        Values Count;
        for (const int I : Rows) {
            const auto& R=model_->Row(I);
            Enabled &= R.detailed_ && R.original_.state_==meta::ReadState::Hit && !R.original_.truncated_;
            if (I==Rows.first()) First=R.Value(Key);
            else if (First!=R.Value(Key)) Multiple=true;
            Changed|=R.pending_.contains(Key);
            if (Total.isEmpty()) continue;
            if (I==Rows.first()) Count=R.Value(Total);
            else if (Count!=R.Value(Total)) Multiple=true;
            Changed|=R.pending_.contains(Total);
        }
        if (!E) {
            rating_->setEnabled(Enabled);
            rating_->setValue(First.isEmpty() || Multiple ? -1 : FieldText(Key,First).toInt());
            rating_->setMixed(Multiple);
            return;
        }
        if (auto* Combo=qobject_cast<QComboBox*>(E->parentWidget())) Combo->setEnabled(Enabled);
        E->setEnabled(Enabled);
        E->setPlaceholderText(Multiple ? tr("<여러 값 유지>") : Changed && First.isEmpty() ? tr("<비움>")
            : pane_ && Enabled && First.isEmpty() ? tr("비어 있음") : QString());
        E->setText(Multiple ? QString() : FieldText(Key,First)+(Count.isEmpty() ? QString() : " / "+FieldText(Total,Count)));
        auto Font=fm::style::pixelFont(font(),pane_ ? 15 : 12.5);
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
        const auto Total=parts(Key).value(1);
        if (Clear) {
            FieldMap Fields{{Key,{}}};
            if (!Total.isEmpty()) Fields.insert(Total,{});
            if (!model_->Apply(Rows,Fields)) return;
            updateField(Key);
        } else if (Text.isEmpty()) {
            // An empty draft means keep. Only the explicit clear action removes a field.
            for (int I : Rows) {
                for (const auto& Part : parts(Key)) model_->Row(I).pending_.remove(Part);
                model_->Notify(I);
            }
        } else {
            // 상세 칸의 "8 / 9". 빗금 뒤를 지우면 전체 수도 지운다.
            const auto Number=Total.isEmpty() ? Text : Text.section('/',0,0).trimmed();
            const auto Whole=Total.isEmpty() ? QString() : Text.section('/',1).trimmed();
            const auto Parsed=ParseField(Key,Number);
            const auto Count=Whole.isEmpty() ? std::optional<Values>(Values{}) : ParseField(Total,Whole);
            FieldMap Fields;
            if (Parsed) Fields.insert(Key,*Parsed);
            if (Count && !Total.isEmpty()) Fields.insert(Total,*Count);
            if (!Parsed || !Count || !model_->Apply(Rows,Fields)) {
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
        if (artLinks_) artLinks_->setVisible(Enabled && !Image.isNull() && !pane_);
        if (artButtons_) artButtons_->setVisible(Enabled && !Image.isNull() && pane_);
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

    bool TagForm::FocusField(const QString& Name)
    {
        const auto Key=pane_ && Name=="tag.trackTotal" ? QStringLiteral("tag.track") : pane_ && Name=="tag.discTotal" ? QStringLiteral("tag.disc") : Name;
        if (!field(Key) && Valid() && !targets(Key).isEmpty()) {
            extended_=true;
            if (!pane_) more_->setText(tr("간단히 ▴"));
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
            for (const auto& Part : parts(Key)) if (Pending.contains(Part)) previous_[I].insert(Part,Pending.value(Part));
        }
    }

    bool TagForm::CancelField()
    {
        const auto Key=CurrentField();
        if (Key.isEmpty() || Key!=draft_) return false;
        for (int I : targets(Key)) {
            auto& Pending=model_->Row(I).pending_;
            for (const auto& Part : parts(Key)) {
                if (previous_.value(I).contains(Part)) Pending[Part]=previous_[I][Part];
                else Pending.remove(Part);
            }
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

namespace hc::tag
{
    QJsonObject TagForm::CaptureRow(const TagRow& Row)
    {
        FieldMap Before;
        QJsonObject Images;
        for (auto It=Row.pending_.cbegin();It!=Row.pending_.cend();++It) {
            Before.insert(It.key(),Row.original_.fields_.value(It.key()));
            if (It.key()=="tag.artwork") for (const auto& Item : It.value())
                if (const auto* Ref=std::get_if<meta::BinaryRef>(&Item.value_))
                    Images.insert(QString::fromLatin1(Ref->sha256_.toHex()),QString::fromLatin1(Row.images_.value(Ref->sha256_).toBase64()));
        }
        return {{"path",Row.path_},{"key",meta::FileJson(Row.original_.key_)},{"before",EncodeFields(Before)},
                {"changes",EncodeFields(Row.pending_)},{"lyrics",Row.pendingLrc_},{"images",Images}};
    }

    bool TagForm::RestoreRow(TagRow& Row,const QJsonObject& Item)
    {
        // 경로가 같아도 파일이 교체되었거나 수정됐으면 현재 내용에 이전 편집을 덧씌우지 않는다.
        if (!Row.Media() || Row.missing_ || !Row.detailed_ || Row.Dirty() || Row.original_.truncated_ ||
            Row.original_.state_!=meta::ReadState::Hit || !Row.original_.key_.IsValid() ||
            Item["path"].toString()!=Row.path_ || Item["key"].toObject()!=meta::FileJson(Row.original_.key_)) return false;
        const auto Changes=DecodeFields(Item["changes"].toObject());
        if (!Changes) return false;
        const auto Before=Item["before"].toObject();
        QHash<QByteArray,QByteArray> Images;
        for (auto It=Changes->cbegin();It!=Changes->cend();++It) {
            if (!Supports(Row.path_,It.key())) return false;
            if (It.key()!="tag.artwork") {
                if (Before[It.key()]!=EncodeFields({{It.key(),Row.original_.fields_.value(It.key())}}).value(It.key())) return false;
                continue;
            }
            for (const auto& Value : It.value()) {
                const auto& Ref=std::get<meta::BinaryRef>(Value.value_);
                const auto Data=QByteArray::fromBase64(Item["images"].toObject()[QString::fromLatin1(Ref.sha256_.toHex())].toString().toLatin1());
                if (Data.size()!=Ref.size_ || QCryptographicHash::hash(Data,QCryptographicHash::Sha256)!=Ref.sha256_) return false;
                Images.insert(Ref.sha256_,Data);
            }
        }
        if (Changes->contains("tag.artwork")) {
            const auto Original=DecodeFields({{"tag.artwork",Before["tag.artwork"]}});
            if (!Original) return false;
            Row.original_.fields_["tag.artwork"]=Original->value("tag.artwork");
            Row.images_=Images;
            Row.artworkLoaded_=true;
        }
        Row.pending_=*Changes;
        Row.pendingLrc_=Item["lyrics"].toString();
        return true;
    }

    QJsonObject TagForm::CaptureInput() const
    {
        QJsonObject Fields;
        for (auto It=edits_.cbegin();It!=edits_.cend();++It)
            if (It.key()==draft_ || invalid_.contains(It.key()))
                Fields[It.key()]=QJsonObject{{"text",It.value()->text()},{"cursor",It.value()->cursorPosition()},
                                             {"invalid",invalid_.contains(It.key())}};
        return {{"fields",Fields},{"field",draft_},{"extended",extended_}};
    }

    void TagForm::RestoreInput(const QJsonObject& Input)
    {
        SetExtended(Input["extended"].toBool());
        const auto Fields=Input["fields"].toObject();
        for (auto It=Fields.begin();It!=Fields.end();++It) {
            auto* Edit=edits_.value(It.key());
            if (!Edit || !Edit->isEnabled()) continue;
            const auto Field=It.value().toObject();
            Edit->setText(Field["text"].toString());
            Edit->setCursorPosition(std::clamp(Field["cursor"].toInt(),0,int(Edit->text().size())));
            if (Field["invalid"].toBool()) invalid_.insert(It.key());
        }
        draft_=Input["field"].toString();
        if (!Valid()) notice_->setText(tr("입력을 확인하세요."));
    }
}

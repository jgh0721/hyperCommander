#include "stdafx.h"
#include "previewPane.hpp"

/// 모듈
#include "resultModel.hpp"
#include "searchStyle.hpp"
#include "searchWindow.hpp"
#include "runtime/previewController.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QLabel>
#include <QResizeEvent>

namespace hc::search
{
    namespace
    {
        class Value final : public QLabel
        {
        public:
            Value(QWidget* Parent, QString Id, int Size, T Ink, bool Right = false) : QLabel(Parent)
            {
                setObjectName(Id);
                setTextFormat(Qt::PlainText);
                setAlignment(Qt::AlignVCenter | (Right ? Qt::AlignRight : Qt::AlignLeft));
                setFace(this,Size);
                setProperty("previewInk",int(Ink));
                setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
                auto Palette = palette();
                Palette.setColor(QPalette::WindowText,themeColorsFor(Parent)[Ink]);
                setPalette(Palette);
            }
            void Set(QString Text)
            {
                setAccessibleName(Text);
                setToolTip(Text);
                setText(fontMetrics().elidedText(Text,Qt::ElideRight,width()));
            }
        protected:
            void resizeEvent(QResizeEvent* Event) override
            {
                QLabel::resizeEvent(Event);
                setText(fontMetrics().elidedText(accessibleName(),Qt::ElideRight,width()));
            }
        };
    }

    PreviewPane::PreviewPane(QWidget* Window, const WindowServices& Services, const QJsonObject& Dock)
        : QWidget(Window), follow_(Dock["follow"].toBool(true))
    {
        setObjectName("previewContent");
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(0,0,0,0);
        Layout->setSpacing(0);
        auto* Top = new Strip(this,"pvTop",32,[](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            P.fillRect(0,31,R.width(),1,C[T::Line]);
        });
        Layout->addWidget(Top);
        auto* Header = Top->Row();
        followButton_ = new BarButton(Top,"follow",tr("선택 따라가기"),94,24,BarButton::Flat);
        followButton_->setToolTip("Ctrl+Alt+F11");
        followButton_->setCheckable(true);
        followButton_->setChecked(follow_);
        Header->addWidget(followButton_);
        file_ = new Value(Top,"pvFile",12,T::Fg3,true);
        Header->addWidget(file_,1);
        connect(followButton_,&QAbstractButton::clicked,this,&PreviewPane::ToggleFollow);

        auto* Body = new Strip(this,"pvBody",0);
        Layout->addWidget(Body,1);
        auto* Center = new QVBoxLayout(Body);
        Center->setContentsMargins(12,12,12,12);
        Center->setSpacing(8);
        auto* View = new QWidget(Body);
        View->setObjectName("pvViewer");
        Center->addWidget(View,1);
        auto* Surface = new QVBoxLayout(View);
        Surface->setContentsMargins(0,0,0,0);
        Surface->setSpacing(0);
        empty_ = new QLabel(tr("고른 항목이 없습니다"),View);
        empty_->setObjectName("pvEmpty");
        empty_->setAlignment(Qt::AlignCenter);
        empty_->setWordWrap(true);
        empty_->setFont(face(this,14));
        Surface->addWidget(empty_);
        lost_ = new Strip(View,"pvLost",0,[this](QPainter& P,const Colors& C,QRect R) {
            const auto Title = tr("%1에 연결할 수 없습니다").arg(origin_.pc_), Text = tr("다시 연결되면 이어서 표시합니다.");
            int Y = (R.height()-32-2*(12+20))/2;
            paintGlyph(&P,G::Computer,QRect((R.width()-32)/2,Y,32,32),C[T::Fg2]);
            const auto Line = [&](const QString& Value,bool Strong,T Ink) {
                Y += Strong ? 44 : 32;
                P.setFont(face(this,15,Strong));
                P.setPen(C[Ink]);
                P.drawText(QRect(24,Y,R.width()-48,20),Qt::AlignCenter,P.fontMetrics().elidedText(Value,Qt::ElideMiddle,R.width()-48));
            };
            Line(Title,true,T::Fg);
            Line(Text,false,T::Fg2);
        });
        lost_->hide();
        Surface->addWidget(lost_);
        auto* Info = new Strip(Body,"pvInfo",16);
        Center->addWidget(Info);
        auto* Detail = Info->Row(0,0);
        format_ = new Value(Info,"pvFormat",12,T::Fg2);
        engine_ = new Value(Info,"pvEngine",12,T::Fg2,true);
        Detail->addWidget(format_,2);
        Detail->addWidget(engine_,1);

        auto* Properties = new Strip(this,"pvProps",145,[](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            P.fillRect(0,0,R.width(),1,C[T::Line]);
        });
        Layout->addWidget(Properties);
        auto* Rows = new QGridLayout(Properties);
        Rows->setContentsMargins(16,9,16,8);
        Rows->setHorizontalSpacing(8);
        Rows->setVerticalSpacing(2);
        for (auto Caption : {"이름","위치","크기","수정한 날짜","만든 날짜"}) {
            const int I = int(values_.size());
            auto* Label = new Value(Properties,"pvLabel"+QString::number(I),14,T::Fg3);
            Label->setFixedSize(88,24);
            Label->Set(tr(Caption));
            labels_.append(Label);
            Rows->addWidget(Label,I,0);
            auto* ValueText = new Value(Properties,"pvValue"+QString::number(I),14,I == 1 || I == 4 ? T::Fg2 : T::Fg);
            Rows->addWidget(ValueText,I,1);
            values_.append(ValueText);
        }

        auto* Bottom = new Strip(this,"pvActions",48,[](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Foot]);
            P.fillRect(0,0,R.width(),1,C[T::Line]);
        });
        Layout->addWidget(Bottom);
        auto* Actions = Bottom->Row();
        Actions->setContentsMargins(8,9,8,7);
        auto* Open = new BarButton(Bottom,"pvOpen",tr("열기"),107,32,BarButton::Primary);
        Open->plainOff_ = true;
        Open->hint_ = "Enter";
        open_ = Open;
        Actions->addWidget(open_);
        auto* Location = new BarButton(Bottom,"pvLocation",tr("원본 위치 열기"),135,32);
        Location->plainOff_ = true;
        location_ = Location;
        Actions->addWidget(location_);
        Actions->addStretch();
        auto* More = new BarButton(Bottom,"pvMore",{},32,32);
        More->glyph_ = G::More;
        More->setAccessibleName(tr("미리 보기 메뉴"));
        Actions->addWidget(More);
        connect(open_,&QAbstractButton::clicked,this,[this] { emit command("pvOpen"); });
        connect(location_,&QAbstractButton::clicked,this,[this] { emit command("pvLocation"); });
        connect(More,&QAbstractButton::clicked,this,[this] { emit command("pvMore"); });

        controller_ = new PreviewController(Window,View,Services.viewerConfig_,Services.previewSource_,Dock["maxMB"].toInt(64),Services.peers_.document_);
        connect(controller_,&PreviewController::created,this,[this](QDateTime Time) {
            // 다른 PC의 파일은 색인에 있는 값만 보인다.
            if (origin_.uri_.isEmpty()) static_cast<Value*>(values_[4])->Set(Time.isValid() ? tr("파일에서 읽음 · ")+Time.toString("yyyy-MM-dd HH:mm") : QString{});
        });
        connect(controller_,&PreviewController::formatChanged,this,[this](const QString& Format) {
            static_cast<Value*>(format_)->Set(Format);
        });
        connect(controller_,&PreviewController::opened,this,[this](QString Format,QString Engine) {
            static_cast<Value*>(format_)->Set(Format);
            static_cast<Value*>(engine_)->Set(Engine);
            emit viewerReady();
        });
        connect(controller_,&PreviewController::message,this,[this](const QString& Text) {
            empty_->setText(Text);
            empty_->setVisible(!Text.isEmpty() && !origin_.lost_);
        });
        connect(controller_,&PreviewController::followRequested,this,[this] { setFollow(true); });
    }

    PreviewPane::~PreviewPane() { delete controller_; }

    void PreviewPane::Select(const index::SearchRow* Row, QString Phrase, bool Disconnected, PreviewOrigin Origin)
    {
        const bool Changed = disconnected_ != Disconnected;
        disconnected_ = Disconnected;
        selectionPhrase_ = std::move(Phrase);
        selection_ = Row ? *Row : index::SearchRow{};
        selectionOrigin_ = std::move(Origin);
        // 따라가지 않을 때도 보고 있는 파일의 PC가 끊기거나 돌아온 것은 알린다.
        if (active_ && !follow_ && origin_.uri_ == selectionOrigin_.uri_ && origin_ != selectionOrigin_ && !controller_->Pinned())
            display(current_,currentPhrase_,selectionOrigin_);
        if (!active_ || (!follow_ && !current_.path_.isEmpty())) return;
        if (controller_->Pinned()) { setFollow(false); return; }
        if (Changed || origin_ != selectionOrigin_ || currentPhrase_ != selectionPhrase_ || selection_.path_ != current_.path_ || selection_.modified_ != current_.modified_ || selection_.size_ != current_.size_)
            display(selection_,selectionPhrase_,selectionOrigin_);
    }

    void PreviewPane::Configure(const QJsonObject& Dock,const QFont& Font)
    {
        for (auto* Label : findChildren<QLabel*>()) {
            const auto Ink = Label->property("previewInk");
            if (!Ink.isValid()) continue;
            auto Palette = Label->palette();
            Palette.setColor(QPalette::WindowText,themeColorsFor(this)[T(Ink.toInt())]);
            Label->setPalette(Palette);
            if (Label!=empty_) static_cast<Value*>(Label)->Set(Label->accessibleName());
        }
        controller_->Configure(Dock["maxMB"].toInt(64),Font);
        const bool Follow = Dock["follow"].toBool(true);
        if (Follow!=follow_ && !controller_->Pinned()) setFollow(Follow);
    }

    void PreviewPane::ToggleFollow()
    {
        if (follow_) setFollow(false);
        else {
            followButton_->setChecked(false);
            controller_->Resume();
        }
    }

    void PreviewPane::setFollow(bool Follow)
    {
        follow_ = Follow;
        followButton_->setChecked(Follow);
        if (Follow && active_) display(selection_,selectionPhrase_,selectionOrigin_);
        emit followed(Follow);
    }

    void PreviewPane::display(const index::SearchRow& Row, const QString& Phrase, const PreviewOrigin& Origin)
    {
        const bool Remote = !Origin.uri_.isEmpty();
        // 끊긴 동안에는 뷰어를 닫고 까닭을 보인다. 다시 연결되면 같은 파일을 이어서 연다.
        const bool Lost = Origin.lost_;
        current_ = Row;
        origin_ = Origin;
        lost_->setVisible(Lost);
        empty_->setVisible(!Lost);
        const auto Captions = Remote ? std::array{"이름","PC","위치","크기","수정한 날짜"} :
            std::array{"이름","위치","크기","수정한 날짜","만든 날짜"};
        for (int I = 0; I < labels_.size(); ++I) {
            static_cast<Value*>(labels_[I])->Set(tr(Captions[I]));
            const auto Ink = I == (Remote ? 2 : 1) || (!Remote && I == 4) ? T::Fg2 : T::Fg;
            values_[I]->setProperty("previewInk",int(Ink));
            auto Palette = values_[I]->palette();
            Palette.setColor(QPalette::WindowText,themeColorsFor(this)[Ink]);
            values_[I]->setPalette(Palette);
        }
        const bool Have = !Row.path_.isEmpty();
        const auto Name = QFileInfo(Row.path_).fileName();
        static_cast<Value*>(file_)->Set(Name);
        static_cast<Value*>(format_)->Set({});
        static_cast<Value*>(engine_)->Set({});
        const bool Offline = disconnected_ && !Have;
        auto* Properties = values_.first()->parentWidget();
        Properties->setFixedHeight(Have ? 145 : 17);
        for (auto* Label : Properties->findChildren<QLabel*>()) Label->setVisible(Have);
        format_->parentWidget()->setVisible(Have && !Lost);
        setFace(empty_,Have ? 14 : 15);
        empty_->setProperty("previewInk",int(Have ? T::Fg : T::Fg2));
        auto Palette = empty_->palette();
        Palette.setColor(QPalette::WindowText,themeColorsFor(this)[Have ? T::Fg : T::Fg2]);
        empty_->setPalette(Palette);
        for (auto* Button : {open_,location_}) {
            Button->setEnabled((Have || Offline) && !Lost);
            Button->setToolTip(Lost ? tr("연결이 끊긴 PC의 파일입니다. 다시 연결되면 열 수 있습니다.") : QString{});
        }
        const auto Time = QDateTime::fromMSecsSinceEpoch(qint64(Row.modified_/10000)-11644473600000LL);
        const auto Size = tr("%1 바이트 (%2)").arg(QLocale(QLocale::Korean).toString(Row.size_),ResultSize(Row.size_));
        QStringList Text{Name,QDir::toNativeSeparators(QFileInfo(Row.path_).path()),
            Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY ? tr("하위 포함 크기는 계산 후 표시") : Size,
            Row.modified_ ? Time.toString("yyyy-MM-dd HH:mm:ss") : QString{},{}};
        if (Remote) Text.insert(1,Lost ? tr("%1 · 연결 끊김").arg(Origin.pc_) : Origin.pc_);
        for (int I = 0; I < values_.size(); ++I) static_cast<Value*>(values_[I])->Set(Have ? Text[I] : QString{});
        currentPhrase_ = Phrase;
        auto* Detail = static_cast<QBoxLayout*>(format_->parentWidget()->layout());
        for (auto* Label : {format_,engine_}) {
            auto Font = face(this,12);
            if (!currentPhrase_.isEmpty()) {
                Font.setHintingPreference(QFont::PreferNoHinting);
                Font.setLetterSpacing(QFont::AbsoluteSpacing,-0.15);
            }
            Label->setFont(Font);
        }
        Detail->setSpacing(currentPhrase_.isEmpty() ? 8 : 3);
        Detail->setStretch(0,currentPhrase_.isEmpty() ? 2 : 251);
        Detail->setStretch(1,currentPhrase_.isEmpty() ? 1 : 80);
        if (Lost) controller_->Stop();
        else controller_->Select(Row,currentPhrase_,Origin.uri_);
        if (Offline) empty_->setText(tr("결과가 없어 미리 볼 항목이 없습니다"));
    }

    void PreviewPane::showEvent(QShowEvent* Event)
    {
        QWidget::showEvent(Event);
        active_ = true;
        if (follow_ || current_.path_.isEmpty()) display(selection_,selectionPhrase_,selectionOrigin_);
        else display(current_,currentPhrase_,origin_);
    }

    void PreviewPane::hideEvent(QHideEvent* Event)
    {
        active_ = false;
        controller_->Stop();
        QWidget::hideEvent(Event);
    }

    void PreviewPane::paintEvent(QPaintEvent*)
    {
        QPainter(this).fillRect(rect(),themeColorsFor(this)[T::Surface]);
    }
}

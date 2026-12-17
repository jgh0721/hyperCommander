#include "stdafx.h"
#include "plexPinDialog.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QPainter>
#include <QFontDatabase>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/ProgressRing.h>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcPlexPinDialog, "hc.tag.online.plexPinDialog")

namespace hc::tag::online
{
    using namespace fm::ui;

    namespace {
        class PinCode final : public QLabel
        {
            void paintEvent(QPaintEvent* Event) override
            {
                using namespace fm::style;
                const auto& Colors=themeColorsFor(this);
                const auto Radius=squareCorners(Colors) ? 0 : Colors.isPaperFluent() ? 8 : 6;
                {
                    QPainter Painter(this);
                    Painter.setRenderHint(QPainter::Antialiasing);
                    Painter.setPen(Colors[Token::Line]);
                    Painter.setBrush(Colors[Token::Surface]);
                    Painter.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),Radius,Radius);
                }
                QLabel::paintEvent(Event);
            }
        };
    }

    PlexPinDialog::PlexPinDialog(LookupClient* Client,QWidget* Parent,int TimeoutMs)
        : QDialog(Parent),client_(Client),timeoutMs_(TimeoutMs)
    {
        setObjectName("plexPin");
        setWindowTitle(tr("Plex 연결"));
        setMinimumWidth(430);
        auto* Root=new QVBoxLayout(this);
        Root->setContentsMargins(16,16,16,14);
        Root->setSpacing(14);
        auto Page=[Root](QWidget*& Box) {
            Box=new QWidget;
            Root->addWidget(Box);
            auto* Layout=new QVBoxLayout(Box);
            Layout->setContentsMargins(0,0,0,0);
            Layout->setSpacing(12);
            return Layout;
        };
        auto* Wait=Page(waiting_);
        Wait->addWidget(new Label(tr("plex.tv/link 에서 로그인한 뒤 아래 코드를 입력하세요.")));
        code_=new PinCode;
        code_->setObjectName("plexCode");
        code_->setAlignment(Qt::AlignCenter);
        code_->setTextFormat(Qt::PlainText);
        const auto Appearance=settings::AppSettings().Read(settings::Section::Appearance).toObject();
        auto Font=theme::AreaFonts(Appearance["fonts"].toObject()).list_;
        fonts::RegisterBundledFonts(Font.family());
        if (!QFontDatabase::isFixedPitch(Font.family())) {
            fonts::RegisterBundledFonts("D2Coding");
            Font.setFamilies({"D2Coding","Consolas"});
        }
        Font.setPixelSize(36);
        Font.setLetterSpacing(QFont::AbsoluteSpacing,14);
        code_->setFont(Font);
        code_->setMinimumHeight(70);
        code_->setIndent(0);
        Wait->addWidget(code_);
        auto* Actions=new QHBoxLayout;
        auto* Open=new Button(tr("plex.tv/link 열기"));
        Open->setRole(Button::Primary);
        auto* Copy=new Button(tr("코드 복사"));
        Actions->addWidget(Open);
        Actions->addWidget(Copy);
        Actions->addStretch();
        Wait->addLayout(Actions);
        connect(Open,&Button::clicked,this,[]{QDesktopServices::openUrl(QUrl("https://plex.tv/link"));});
        connect(Copy,&Button::clicked,this,[this]{QApplication::clipboard()->setText(code_->text());});
        auto* Status=new QHBoxLayout;
        auto* Ring=new ProgressRing;
        Ring->setFixedSize(16,16);
        Ring->setTextVisible(false);
        Ring->setBusy(true);
        Status->addWidget(Ring);
        Status->addWidget(new Label(tr("연결을 기다리는 중"),Label::Summary),1);
        time_=new Label({},Label::Minor);
        time_->setObjectName("plexTime");
        Status->addWidget(time_);
        Wait->addLayout(Status);
        auto* Bar=new ProgressBar;
        Bar->setThickness(ProgressBar::ThinBar);
        Bar->setRange(0,timeoutMs_);
        bar_=Bar;
        Wait->addWidget(Bar);

        auto* Success=Page(success_);
        auto* Title=new QHBoxLayout;
        auto* Icon=new QLabel;
        Icon->setObjectName("plexConnectedIcon");
        const auto PaintIcon=[Icon] {
            using namespace fm::style;
            Icon->setPixmap(glyphIcon(Glyph::CheckCircle,themeColorsFor(Icon)[Token::Ok],20).pixmap({20,20},Icon->devicePixelRatioF()));
        };
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,Icon,PaintIcon);
        Title->addWidget(Icon);
        auto* Heading=new Label(tr("연결되었습니다"),Label::Heading);
        Heading->setTone(Label::Ok);
        Title->addWidget(Heading,1);
        Success->addLayout(Title);
        PaintIcon();
        auto* Info=new QGridLayout;
        account_=new Label;
        account_->setTextFormat(Qt::PlainText);
        account_->setObjectName("plexAccount");
        Info->addWidget(new Label(tr("계정"),Label::Minor),0,0);
        Info->addWidget(account_,0,1);
        Info->addWidget(new Label(tr("저장"),Label::Minor),1,0);
        Info->addWidget(new Label(tr("이 PC 사용자 DPAPI 로 보호")),1,1);
        Info->setColumnMinimumWidth(0,70);
        Info->setColumnStretch(1,1);
        Success->addLayout(Info);
        Success->addWidget(new Label(tr("작품 정보에서 Plex를 쓰려면 ‘Plex 클라우드 사용’을 켜세요."),Label::Help));

        auto* Failure=Page(failure_);
        auto* Reason=new Label({},Label::Heading);
        Reason->setTone(Label::Warn);
        Reason->setObjectName("plexReason");
        reason_=Reason;
        Failure->addWidget(Reason);
        message_=new Label({},Label::Description);
        Failure->addWidget(message_);
        auto* Footer=new QHBoxLayout;
        Footer->addStretch();
        auto* Retry=new Button(tr("새 코드 받기"));
        retry_=Retry;
        Retry->setObjectName("plexRetry");
        Retry->setRole(Button::Primary);
        Footer->addWidget(Retry);
        auto* Close=new Button(tr("취소"));
        close_=Close;
        Close->setObjectName("plexClose");
        Footer->addWidget(Close);
        Root->addLayout(Footer);
        connect(Retry,&Button::clicked,this,&PlexPinDialog::start);
        connect(Close,&Button::clicked,this,[this]{if (success_->isVisible()) accept(); else reject();});
        connect(this,&QDialog::finished,this,&PlexPinDialog::stop);
        connect(&countdown_,&QTimer::timeout,this,[this]{expired();});
        start();
    }

    void PlexPinDialog::stop()
    {
        countdown_.stop();
        client_->CancelAll(this);
        pin_=0;
        code_->clear();
    }

    void PlexPinDialog::start()
    {
        stop();
        waiting_->hide();
        success_->hide();
        failure_->show();
        reason_->setText(tr("코드를 받는 중…"));
        message_->hide();
        retry_->hide();
        adjustSize();
        client_->Request({Service::Plex,"/api/v2/pins","ko-KR",0,{},false,true},this,[this](Reply Result) {
            if (error(Result)) return;
            const auto Pin=QJsonDocument::fromJson(Result.data_).object();
            pin_=Pin["id"].toInteger();
            const auto Code=Pin["code"].toString();
            if (pin_<=0 || !QRegularExpression("^[A-Za-z0-9]{4}\\z").match(Code).hasMatch())
                return failed(tr("응답을 이해할 수 없습니다"));
            code_->setText(Code);
            failure_->hide();
            waiting_->show();
            deadline_=QDeadlineTimer(timeoutMs_,Qt::PreciseTimer);
            countdown_.start(100);
            expired();
            adjustSize();
            // LookupClient meters the first poll from POST and every subsequent GET.
            poll();
        });
    }

    bool PlexPinDialog::expired()
    {
        const auto Left=deadline_.remainingTime();
        if (Left<=0) {
            failed(tr("코드 유효 시간이 지났습니다"));
            message_->setText(tr("2분 안에 연결되지 않았습니다. 새 코드를 받아 다시 입력하세요."));
            return true;
        }
        const auto Seconds=(Left+999)/1000;
        time_->setText(tr("%1:%2 남음").arg(Seconds/60).arg(Seconds%60,2,10,QChar('0')));
        bar_->setValue(int(Left));
        return false;
    }

    bool PlexPinDialog::error(const Reply& Result)
    {
        if (Result.error_.isEmpty()) return false;
        failed(Result.error_=="tag-online-response" ? tr("응답을 이해할 수 없습니다") :
            tr("plex.tv 에 연결할 수 없습니다"));
        return true;
    }

    void PlexPinDialog::failed(const QString& Reason)
    {
        stop();
        waiting_->hide();
        reason_->setText("⚠  "+Reason);
        message_->setText(tr("새 코드를 받아 다시 시도하세요."));
        message_->show();
        failure_->show();
        retry_->show();
        adjustSize();
    }

    void PlexPinDialog::poll()
    {
        client_->Request({Service::Plex,QString("/api/v2/pins/%1").arg(pin_),"ko-KR",0,{},false,true},this,
            [this](Reply Result) {
                if (expired() || error(Result)) return;
                const auto Pin=QJsonDocument::fromJson(Result.data_).object();
                const auto Token=Pin["authToken"];
                if ((Pin.contains("id") && Pin["id"].toInteger()!=pin_) ||
                    (Token.isUndefined() && !Pin.contains("id")) || (!Token.isNull() && !Token.isUndefined() && !Token.isString()))
                    return failed(tr("응답을 이해할 수 없습니다"));
                if (Token.toString().isEmpty()) return poll();
                if (!QRegularExpression("^[!-~]{1,4096}\\z").match(Token.toString()).hasMatch())
                    return failed(tr("응답을 이해할 수 없습니다"));
                verify(Token.toString().toLatin1());
            });
    }

    void PlexPinDialog::verify(const QByteArray& Token)
    {
        client_->Request({Service::Plex,"/api/v2/user","ko-KR",0,{},false,true,Token},this,[this,Token](Reply Result) {
            if (expired()) return;
            const auto User=QJsonDocument::fromJson(Result.data_).object()["username"].toString().trimmed();
            if (!Result.error_.isEmpty() || User.isEmpty() || User.size()>128)
                return failed(tr("Plex 계정을 확인할 수 없습니다"));
            if (!client_->SetKey(Service::Plex,Token)) return failed(tr("키를 저장할 수 없습니다."));
            stop();
            waiting_->hide();
            account_->setText(User);
            success_->show();
            close_->setText(tr("닫기"));
            static_cast<Button*>(close_)->setRole(Button::Primary);
            adjustSize();
        });
    }
}

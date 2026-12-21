#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "runtime/hcBridge.hpp"

/// 고유 라이브러리
#include "UniqueLibs/solTypeDefs_Ver.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

namespace hc::search
{
    using namespace settingsUi;

    void SettingsDialog::aboutPage(QWidget* Page)
    {
        auto* Box = Card(Page,"indexer",tr("색인기"),{0,88,880,226});
        Field(Box,57,tr("상태"));
        Field(Box,97,tr("볼륨"));
        Field(Box,137,tr("내용 색인"));
        const bool Service = stats_["mode"]=="service" || page("layout")["knownService"].toBool();
        const auto Volumes = stats_["volumes"].toArray();
        QStringList Summary;
        bool Ready = !Volumes.empty(), Counts = Ready;
        for (const auto& Value : Volumes.empty() ? services_.volumes_ : Volumes) {
            const auto V = Value.toObject();
            auto Root = V["root"].toString();
            if (Root.size()>=2 && Root[1]==':') Root.truncate(2);
            if (V["entries"].isDouble()) Root += " "+QLocale().toString(V["entries"].toInteger());
            else Counts = false;
            Ready &= V["state"]=="ready";
            Summary << Root;
        }
        const auto Content = stats_["content"].toObject()["state"].toString();
        const auto Status = stats_.isEmpty() ? tr("색인기에 연결할 수 없음") :
            (Ready ? tr("최신") : tr("색인 중")) + (Service ? tr(" · 서비스 모드") : tr(" · 사용자 모드(로그온 시작)"));
        auto* Dot = new Strip(Box,"indexState",16,[Ready,this](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            P.setRenderHint(QPainter::Antialiasing);
            P.setBrush(C[Ready ? T::Ok : stats_.isEmpty() ? T::Danger : T::Warn]);
            P.setPen(Qt::NoPen);
            P.drawEllipse(0,4,8,8);
        });
        Dot->setGeometry(193,65,16,16);
        Label(Box,Status,{209,57,640,32});
        const auto Text = Summary.join(" · ")+(Counts ? tr(" 개") : "");
        auto* Drives = Label(Box,{},{193,97,670,32});
        Drives->setText(Drives->fontMetrics().elidedText(Text,Qt::ElideRight,670));
        Drives->setAttribute(Qt::WA_TransparentForMouseEvents,false);
        Drives->setToolTip(Text);
        Label(Box,Content=="ready" ? tr("켜짐") : Content=="building" ? tr("색인 중") :
            Content=="disabled" ? tr("꺼짐") : "—",{193,137,670,32});
        auto* Index = Button(Box,"openIndex",tr("HC 설정 › 파일 색인 열기"),{193,177,206,32});
        Index->setEnabled(services_.bridge_!=nullptr);
        connect(Index,&QAbstractButton::clicked,this,[this]{ services_.bridge_->OpenSettings(HcBridge::Page::FileIndex); });
        Label(Box,tr("색인 범위 · 실행 방식 · 내용 색인은 HC 에서 정합니다"),{407,177,450,32},12,T::Fg3);
        auto* Info = Card(Page,"info",tr("정보"),{0,330,880,146});
        Field(Info,57,tr("버전"));
        Field(Info,97,tr("설정 파일"));
        Label(Info,tr("HyperSearch %1 · HC 와 함께 업데이트").arg(nsHC::CLIENT_VERSION),{193,57,670,32});
        const auto Path = QFileInfo(services_.settings_->Path());
        auto* Config = new QLineEdit(QDir::toNativeSeparators(Path.absoluteFilePath()),Info);
        Config->setObjectName("config");
        Config->setReadOnly(true);
        Config->setToolTip(Config->text());
        Config->setGeometry(193,97,563,32);
        auto Font = face(Info,13);
        Font.setFamily(page("font")["mono"].toObject()["family"].toString());
        Config->setFont(Font);
        Config->setCursorPosition(0);
        auto* Show = Button(Info,"settingsFolder",tr("폴더 열기"),{764,97,99,32});
        connect(Show,&QAbstractButton::clicked,this,[Path]{ QDesktopServices::openUrl(QUrl::fromLocalFile(Path.absolutePath())); });
    }
}

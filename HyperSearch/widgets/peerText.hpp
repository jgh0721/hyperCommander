#pragma once

/// 모듈
#include "runtime/searchSession.hpp"

/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"

namespace hc::search
{
    inline QString WithPeer(const QString& Name)
    {
        const auto Final = ui::FinalConsonant(Name);
        return Name + (!Final ? "와(과)" : *Final ? "과" : "와");
    }

    // 다른 PC에서 찾지 못한 까닭과 할 일.
    inline QString PeerReason(const SearchSession::Pc& Pc)
    {
        const auto Tr = [](const char* Text) { return QCoreApplication::translate("PeerSearch",Text); };
        switch (Pc.fault_) {
        case PeerFault::None: return {};
        case PeerFault::Updating: return Tr("%1의 HyperCommander가 업데이트하는 중입니다. 끝나면 다시 연결합니다.").arg(Pc.name_);
        case PeerFault::Version: return Tr("양쪽 HyperCommander의 버전이 맞지 않습니다. 최신 버전으로 맞추세요.");
        case PeerFault::Refused: return Tr("%1에서 같은 네트워크의 접속만 받고 있습니다. 설정 › 접속 허용에서 ‘인터넷에서 접속 허용’을 켜세요.").arg(Pc.name_);
        case PeerFault::Revoked: return Tr("%1에서 이 PC의 등록을 해제했습니다. PC 추가를 다시 하세요.").arg(Pc.name_);
        case PeerFault::KeyChanged: return Tr("%1의 지문이 등록한 것과 다릅니다. 같은 PC인지 확인한 뒤 PC 추가를 다시 하세요.").arg(Pc.name_);
        case PeerFault::Unknown: return Tr("이 PC에 %1의 등록 정보가 없습니다. PC 추가를 다시 하세요.").arg(Pc.name_);
        case PeerFault::Denied: return Tr("%1에서 이 PC에 허용한 폴더가 없습니다. 그 PC의 설정 › 접속 허용에서 폴더를 허용하세요.").arg(Pc.name_);
        case PeerFault::IndexOff: return Pc.id_.isEmpty() ? Tr("이 PC의 색인기가 실행 중이 아닙니다.") :
            Tr("%1의 색인기가 실행 중이 아닙니다. 그 PC에서 HyperCommander의 색인 설정을 확인하세요.").arg(Pc.name_);
        case PeerFault::Service: return Tr("%1의 색인기가 서비스 모드라 파일 내용과 미디어 태그로는 찾을 수 없습니다.").arg(Pc.name_);
        case PeerFault::ContentOff: return Tr("%1의 내용 색인이 꺼져 있습니다.").arg(Pc.name_);
        case PeerFault::Query: return Pc.detail_.isEmpty() ? Tr("%1의 색인기가 이 검색을 받지 않았습니다.").arg(Pc.name_) : Pc.detail_;
        case PeerFault::Offline: break;
        }
        return Tr("%1 켜져 있고 HyperCommander가 실행 중인지 확인하세요.").arg(ui::WithSubject(Pc.name_));
    }
}

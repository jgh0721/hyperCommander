#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QStringList>

namespace hc::search
{
    // 한 PC에서 찾을 자리. pc_가 비면 내 PC, folder_가 비면 그 PC의 모든 볼륨이다.
    struct ScopePlace {
        QString pc_, folder_;
        bool operator==(const ScopePlace&) const = default;
    };

    // 설정과 저장한 검색에는 지금까지처럼 문자열 하나로 남긴다.
    //   ""            내 PC의 모든 볼륨        "D:/문서"         내 PC의 폴더
    //   "hc://<id>"   그 PC의 모든 볼륨        "hc://<id>/D:/x"  그 PC의 폴더
    //   "|hc://<id>"  내 PC와 그 PC           "*|hc://<id>"     연결된 모든 PC
    // 세로줄은 Windows 경로에 쓸 수 없고 hc 주소에서는 %7C가 된다.
    struct SearchScope {
        bool all_ = false;
        QList<ScopePlace> places_{ScopePlace{}};

        static SearchScope Parse(const QString& Text);
        QString Text() const;
        bool operator==(const SearchScope&) const = default;
        bool LocalOnly() const { return places_.size() == 1 && places_.first().pc_.isEmpty(); }
        const ScopePlace* Find(const QString& Pc) const;
        // 같은 자리를 다시 고르면 그 PC를 뺀다. 마지막 PC는 남긴다.
        void Toggle(const ScopePlace& Place);
        // 등록이 없는 PC를 빼고, 뺀 PC의 id를 돌려준다.
        QStringList Keep(const QStringList& Registered);
    };

    // 다른 PC의 경로(D:/폴더)와 hc 주소를 바꾼다. 나타낼 수 없으면 빈 문자열이다.
    QString PeerUri(const QString& Pc, const QString& Path = {});
    QString PeerPath(const QString& Uri);
}

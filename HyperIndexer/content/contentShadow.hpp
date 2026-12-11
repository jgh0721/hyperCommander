#pragma once

// 그림자 비교(개발 빌드 전용). BUILD_TESTING 빌드에서만 컴파일되고(HC_CONTENT_SHADOW), 환경 변수 HC_CONTENT_SHADOW=1일 때만 켜진다.
// ContentIndex가 엔진 Upsert에 넘긴 정규화 본문을 그대로 그림자 폴더에 적어 두고, 본문 검색마다 새 색인의 결과 집합을
// 그 본문 전수 확인(P0·P1 정답 하네스, contentOracle)의 결과와 끝에서 끝으로 비교한다. 불일치는 로컬 로그에만 남긴다.

/// 모듈
#include "contentCatalog.hpp"
#include "contentQuery.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBitArray>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QString>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace hc::index
{
    class ContentShadow
    {
    public:
        // Folder는 그 색인의 본문 색인 폴더다. 그림자 폴더는 그 아래 content-shadow이며, 색인을 지울 때 함께 지운다.
        static std::unique_ptr<ContentShadow> FromEnvironment(const QString& Folder);
        explicit ContentShadow(QString Folder);
        void Upsert(FileKey Key, const content::ContentKey& Content, const std::optional<QString>& Body, content::DocStatus Status);
        void Remove(FileKey Key);
        void Flush();
        // 색인을 처음부터 다시 만들 때 그림자도 비운다.
        void Reset();
        // 색인이 지금 그 파일에 대해 가진 콘텐츠(모르면 nullopt). 그림자가 꺼진 실행에서 색인에 들어간 변경을 가려내는 데 쓴다.
        using CurrentContent = std::function<std::optional<content::ContentKey>(FileKey)>;
        // Actual은 색인이 낸 파일 키 전부(범위 제한 없는 검색). 정답과 다른 파일 수를 돌려주고 불일치를 로그에 적는다.
        // Boundary가 있으면 정답 하네스도 같은 낱말 경계로 판정한다. Current가 있으면 그림자 기록이 색인과 다른 파일은
        // 비교에서 빼고 따로 센다(Stale). 처음부터 그림자를 켠 실행에서는 0이어야 한다.
        std::optional<quint64> Compare(QStringView Query, content::ContentBoundary Boundary, const std::vector<FileKey>& Actual,
            const CurrentContent& Current = {});
        quint64 Queries() const { return queries_; }
        quint64 Mismatches() const { return mismatches_; }
        quint64 Stale() const { return quint64(stale_.size()); }
        // 본문이 기록되지 않은 콘텐츠(그림자가 꺼진 실행에서 처음 들어옴)를 가리켜 판정하지 못한 결과 수.
        quint64 Unjudged() const { return unjudged_; }
        QString Folder() const { return folder_; }
    private:
        QString contentName(const content::ContentKey& Content) const;
        std::optional<quint64> run();
        void readLog();
        void validate(const CurrentContent& Current);
        std::vector<uint32_t> references() const;
        // 질의 하나의 결과를 콘텐츠 번호로 접은 것(D: 규모에서 질의마다 파일 키 목록을 들지 않도록).
        struct Pending
        {
            QString query_;
            content::ContentBoundary boundary_;
            QBitArray full_;                    // 그 콘텐츠의 참조를 모두 낸 콘텐츠
            QHash<uint32_t, uint32_t> partial_; // 일부만 낸 콘텐츠 → 낸 파일 수
            quint64 unknown_ = 0, unique_ = 0;  // 그림자가 모르는 파일, 낸 파일 수
            quint64 stale_ = 0;                 // 그림자 기록이 색인과 달라 비교에서 뺀 파일 수
        };
        std::vector<Pending> pending_;
        qsizetype batch_ = 1;
        void append(FileKey Key, const QString& Content);
        QString folder_;
        QFile log_, bodies_;   // files.log: 파일 키 → 콘텐츠, bodies.bin: 새 콘텐츠의 정규화 본문(덧붙이기만 한다)
        std::mutex mutex_;
        quint64 queries_ = 0, mismatches_ = 0, unjudged_ = 0;
        // 비교 사이에 files.log를 처음부터 다시 읽지 않도록 읽은 위치까지의 결과를 들고 있는다(D: 규모 수백만 줄).
        QHash<FileKey, uint32_t> files_;      // 파일 키 → 콘텐츠 번호
        QHash<QByteArray, uint32_t> ordinals_; // 콘텐츠 이름 → 번호
        qint64 logRead_ = 0;
        QSet<FileKey> stale_;                  // 그림자 기록이 색인과 다른 파일(files.log에 새 기록이 오면 다시 비교 대상)
        qint64 validated_ = -1;                // 이 위치까지 읽은 기록으로 색인과 맞춰 보았다
    };
}

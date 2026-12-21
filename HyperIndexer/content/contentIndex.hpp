#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"

/// 선언 헤더파일들
#include "collect/directoryCollector.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "commonLibs/meta/metaTypes.hpp"
#include <QJsonObject>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace hc::index
{
    namespace content { struct QueryPlan; }

    // 본문 색인이 이름 색인에서 받는 것. 이름 색인 스냅샷 하나(또는 폴더 순회 결과 하나)를 감싸며 만든 뒤 바뀌지 않는다.
    // 본문 엔진은 경로를 저장하지 않으므로(파일 키만), 검색 결과의 경로·크기·수정 시각과 정렬 순서는 여기서 받는다.
    class ContentNames
    {
    public:
        virtual ~ContentNames() = default;
        // 파일 키의 현재 행. 없으면 지워졌거나 이 스냅샷이 모르는 파일이다.
        virtual std::optional<SearchRow> Row(FileKey Key) const = 0;
        // 스냅샷의 파일을 경로 순으로 넘긴다(폴더 제외). Visit이 거짓을 돌려주거나 Stop이 켜지면 멈추고 거짓을 돌려준다.
        virtual bool Visit(const std::function<bool(FileKey, const SearchRow&)>& Visit, const std::atomic_bool& Stop) const = 0;
        virtual QString SubtreePath(FileKey Key) const { Q_UNUSED(Key); return {}; }
        virtual bool VisitSubtree(FileKey Key, const std::function<bool(FileKey)>& Visit, const std::atomic_bool& Stop) const
        {
            Q_UNUSED(Key); Q_UNUSED(Visit); return !Stop;
        }
        // Visit과 같되, 잎 이름(UTF-8)과 속성만 보고 Keep이 거짓이면 행(경로)을 만들지 않고 건너뛴다. Keep은 걸러 낼 수 있는 것만
        // 거르고(확장자·폴더), 최종 판정은 호출자가 행으로 다시 한다. 기본 구현은 거르지 않는다.
        using LeafFilter = std::function<bool(QByteArrayView Leaf, quint32 Attributes)>;
        virtual bool VisitFiltered(const LeafFilter& Keep, const std::function<bool(FileKey, const SearchRow&)>& Visit, const std::atomic_bool& Stop) const
        {
            Q_UNUSED(Keep);
            return this->Visit(Visit, Stop);
        }
        // 본문 후보 판정 규칙(시작 Reconcile 순회용). row_는 아래를 모두 합친 행 판정이고 나머지는 그 조각이다.
        struct CandidateRules
        {
            LeafFilter leaf_;                                                          // 경로 없이 거를 수 있는 것(확장자·형식·속성)
            std::function<bool(QStringView Leaf, quint64 Size, quint32 Attributes)> file_;   // 파일 자체(경로 제외) 판정
            std::function<bool(QStringView Name)> excludedName_;                       // 경로 조각 하나가 제외 이름인가(.git 등)
            QStringList excludedFolders_;                                              // 이 경로와 그 아래는 제외
            QStringList roots_;                                                        // 이 아래만 본다
            std::function<bool(const SearchRow&)> row_;                                // 행 하나의 최종 판정
        };
        using CandidateVisitor = std::function<bool(FileKey, QStringView Leaf, quint64 Size, quint64 Modified, quint32 Attributes)>;
        // 본문 후보 파일만 넘긴다(순서 없음). 기본 구현은 VisitFiltered로 행을 만들어 row_로 판정한다. 이름 색인 스냅샷은
        // 경로를 만들지 않고 폴더 단위로 제외를 판정한다(D: 337만 행에서 행마다 PathOf를 만들지 않음).
        virtual bool VisitCandidates(const CandidateRules& Rules, const CandidateVisitor& Visit, const std::atomic_bool& Stop) const;
        // 진행률 표시용 전체 항목 수(폴더 포함 가능, 대략값).
        virtual quint64 Count() const = 0;
        // 후보 파일 키 전체에 한 번에 정렬 순위를 매긴다(작을수록 앞, 모르는 키는 UINT64_MAX). 엔진은 (순위, 키)로 정수 정렬한다.
        // 기본 구현은 Row()로 행을 모아 order::Less로 정렬한다(폴더 순회·시험용 작은 집합).
        using RankFunction = std::function<bool(std::span<const FileKey> Files, std::span<quint64> Ranks)>;
        virtual RankFunction Ranks(SortColumn Column, bool Descending) const;
    };

    // 이름 색인이 본문 쪽에 넘기는 파일 변경. Data는 USN에 내용 변경(덮어쓰기·늘이기·자르기·생성)이 있었는가.
    // Closed는 그 파일의 마지막 USN 기록이 닫힘(USN_REASON_CLOSE)인가 — 쓰기가 끝났으면 본문 쪽이 짧게 모은 뒤 바로 읽고,
    // 아직 쓰는 중이면 닫힘이 오거나 조용해질 때까지(상한 있음) 기다린다. 경로로 알 수 없는 호출자는 닫힌 것으로 둔다.
    struct ContentKeyChange
    {
        FileKey key_;
        bool data_ = true;
        bool closed_ = true;
        bool subtree_ = false;
    };

    struct ContentRelocation
    {
        QString from_, to_;
        quint64 size_, previousModified_, modified_;
    };

    // 한 검색의 결과 커서. 볼륨마다 엔진 검색(세대 고정)과 이름 스냅샷을 붙잡고, 행을 모두 들지 않고 요청한 페이지만 확인해 낸다.
    // 페이지는 앞에서부터 이어 받는 것이 빠르다. 앞 페이지로 돌아가면 처음부터 다시 센다.
    class ContentSnapshot
    {
    public:
        ContentSnapshot();
        ~ContentSnapshot();
        ContentSnapshot(ContentSnapshot&&) noexcept;
        ContentSnapshot& operator=(ContentSnapshot&&) noexcept;
        SearchPage Page(quint32 Offset, quint32 Limit) const;
        // 지금 알고 있는 건수. 정확 건수 확인이 끝나기 전에는 후보 기준 추정치(approximate)다.
        SearchPage Count() const;
    private:
        friend class ContentIndex;
        struct State;
        std::shared_ptr<State> state_;
    };

    class ContentIndex
    {
    public:
        // IndexedRoots: 이름 색인 대상 루트(설정 roots가 비면 본문 루트로 쓴다).
        // NameRoots: 이름 색인이 NamesChanged로 스냅샷을 보내 줄 루트. 여기에 덮이지 않은 본문 루트는 폴더를 직접 훑는다.
        enum class Kind { Body, Properties };
        ContentIndex(const QString& Data, const QJsonObject& Config, const QStringList& IndexedRoots = {}, const QStringList& NameRoots = {},
            Kind Mode = Kind::Body);
        ~ContentIndex();
        void Stop();
        // 볼륨마다 카탈로그를 이름 색인(또는 폴더 순회)과 맞춘다. Rebuild면 새 세대로 처음부터 다시 만든다.
        void Refresh(bool Rebuild = false);
        // 경로로 받는 변경(폴더 순회 볼륨, 시험). 이름 색인 볼륨은 NamesChanged를 쓴다.
        void Changed(const QStringList& Paths, const QList<ContentRelocation>& Relocations = {});
        // 이름 색인 알림. Names는 NameRoot의 새 스냅샷(없으면 nullptr — 그 루트는 폴더 순회로 바꾼다), Changes는 그 사이 바뀐 파일 키.
        // Rebuilt면 그 볼륨만 스냅샷 전체와 카탈로그를 비교(Reconcile)해 차이만 다시 읽는다.
        void NamesChanged(const QString& NameRoot, std::shared_ptr<const ContentNames> Names, const QList<ContentKeyChange>& Changes, bool Rebuilt);
        std::optional<SearchPage> Search(const SearchRequest& Request, const std::atomic_bool& Cancel) const;
        std::optional<ContentSnapshot> Snapshot(const SearchRequest& Request, const std::atomic_bool& Cancel,
            std::shared_ptr<std::atomic_bool> CursorCancel = {}) const;
        QJsonObject Status() const;
        SnippetRow Snippet(const meta::FileKey& File, const content::QueryPlan& Plan, const std::atomic_bool& Cancel) const;
        meta::ReadResult Properties(const meta::FileKey& File, const QStringList& Fields) const;
        // 첫 실행 전환(hcko1 → v2)이 끝나 content.db를 지운 뒤 한 번 부른다. 설정에 tokenizer = hcko2를 적는 일은 호출자 몫이다.
        void SetMigrationDone(std::function<void()> Done);
        // 색인 파일을 Location으로 옮기거나(Move) 옮기지 않고 지운다. 색인을 멈춘 뒤 수행하며, 끝나면 이 객체는 멈춘 채로 남는다.
        // 호출자는 이어서 설정의 content.location을 바꿔 새 ContentIndex를 띄운다. 실패하면 원래 위치의 파일을 그대로 둔다.
        bool Relocate(const QString& Location, bool Move);
        // 본문 색인 파일이 놓이는 폴더(설정 location, 비면 데이터 폴더).
        QString Folder() const;
    private:
        struct State;
        std::shared_ptr<State> state_;
    };
}

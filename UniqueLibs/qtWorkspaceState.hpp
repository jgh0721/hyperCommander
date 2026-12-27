#pragma once
#include <QJsonObject>
#include <QHash>
#include <QMap>
#include <QSet>
#include "settings/appSettings.hpp"
#include <QStringList>
#include <QVector>
#include "commonLibs/storage/storage.hpp"

namespace hc::workspace {
// 탭 잠금. Closed: 폴더 고정(다른 폴더로 가면 새 탭에서 연다), Open: 이동 허용(탭을 떠나면 잠근 폴더로 돌아온다).
enum class TabLockKind { None, Closed, Open };
struct TabLock {
    TabLockKind kind_ = TabLockKind::None;
    storage::Locator location_;
    QString provider_, nativeRoot_, focus_;
};
struct TabState {
    QString id_;
    storage::Locator location_;
    QString provider_;
    QString nativeRoot_;
    QStringList selection_;
    QString focus_;
    QJsonObject view_;
    QVector<storage::Locator> history_;
    QJsonObject historyConnections_;
    int historyIndex_ = -1;
    // 사용자가 붙인 이름과 색(1..MaxTabColor). 비었거나 0이면 폴더 이름을 그대로 쓴다.
    QString name_;
    int color_ = 0;
    TabLock lock_;
};
inline constexpr int MaxTabColor = 6, MaxTabName = 200;
struct PaneState {
    QVector<TabState> tabs_;
    int active_ = 0;
};
struct State {
    QString id_ = "default";
    PaneState left_, right_;
    int activePane_ = 0;
    QByteArray geometry_, layout_;
    // 단독 모드였는지와 상세 칸 너비. layout_ 은 늘 양쪽 보기의 나눔 비율이다.
    QJsonObject solo_;
    QJsonObject defaults_;
    QStringList commandHistory_;
};
struct Loaded {
    State state_;
    QByteArray original_, pending_;
    bool exists_ = false;
    bool writable_ = true;
    QString error_;
};
void RecordNavigation(TabState& Tab, const storage::Locator& Location, int RequestedIndex = -1);
QJsonObject EncodeLocation(const storage::Locator& Location);
std::optional<storage::Locator> DecodeLocation(const QJsonObject& Object);
QString LocationKey(const storage::Locator& Location);
storage::Locator RecoveryParentLocation(const storage::Locator& Location);
QString PluginPath(const storage::Locator& Location);
// Persistent identity survives renames; session identity is never persisted.
QString SelectionKey(const storage::EntrySnapshot& Entry);
QJsonObject MergeView(const QJsonObject& Parent, const QJsonObject& Override);
Loaded Decode(const QByteArray& Bytes);
QByteArray Encode(const State& Value);
// 탭 하나. 작업공간과 탭 묶음이 같은 형식을 쓴다. 이름과 색과 잠금은 있을 때만 적는다.
QJsonObject EncodeTab(const TabState& Tab);
// 이름, 색, 잠금은 형식이 달라도 탭을 버리지 않고 그 값만 버린다.
std::optional<TabState> DecodeTab(const QJsonObject& Object, QString* Error = nullptr);
// 대소문자, 끝의 구분자, 슬래시 방향만 다른 로컬·SMB 위치는 같은 곳으로 본다.
bool SamePlace(const storage::Locator& A, const storage::Locator& B);
Loaded Load(hc::settings::JsonStore& Settings);
bool Save(hc::settings::JsonStore& Settings, Loaded& Previous, const State& Value);

// Metadata belongs to a published snapshot. A missing revision is never reused
// across enumerations; unchanged strong revisions can retain computed values.
// 행마다 항목 사본과 선택 키 문자열을 두지 않는다(300만 행 평면 보기에서 둘이 약 5 GB였다). 선택 키는 64비트 해시로 찾고,
// 항목은 메타데이터 값을 받아도 되는지 확인할 지문(ID · 위치 해시, 크기, 수정 시각, 속성)과 행 번호만 남긴다.
// 값이 붙은 행만 값과 직렬화한 ID를 따로 둔다.
class DirectoryIndex {
public:
    struct Stamp {
        quint64 id_ = 0, locator_ = 0;
        std::uint64_t size_ = 0;
        std::int64_t modified_ = 0;
        std::uint32_t attributes_ = 0;
        bool revision_ = false;
        static Stamp Of(const storage::EntrySnapshot& Entry);
    };
    struct Record { Stamp stamp_; int row_ = -1; };
    using Prepared = QHash<quint64, Record>;
    static quint64 KeyHash(const QString& Key);
    static Prepared Prepare(const std::vector<storage::EntrySnapshot>& Entries);
    void PublishPrepared(Prepared Entries);
    void Publish(const std::vector<storage::EntrySnapshot>& Entries);
    void Append(const std::vector<storage::EntrySnapshot>& Entries, int FirstRow);
    // Publish({})와 같지만 비운 레코드를 돌려준다. 큰 색인의 해제를 다른 스레드로 넘길 때 쓴다.
    Prepared Take() { valued_.clear(); ++generation_; return std::exchange(records_, {}); }
    void Replace(const storage::EntrySnapshot& Entry);
    bool Put(const storage::EntrySnapshot& Entry, const QMap<QString, QString>& Values, quint64 Generation);
    QMap<QString, QString> Metadata(const storage::EntrySnapshot& Entry) const;
    QMap<QString, QMap<QString, QString>> SearchMetadata() const {
        QMap<QString, QMap<QString, QString>> Result;
        for (auto It = valued_.cbegin(); It != valued_.cend(); ++It) Result.insert(QString::fromStdString(It->id_), It->values_);
        return Result;
    }
    qsizetype Count() const { return records_.size(); }
    int Row(const QString& Key) const {
        const auto Found = records_.constFind(KeyHash(Key));
        return Found == records_.cend() ? -1 : Found->row_;
    }
    bool Matches(const storage::EntrySnapshot& Entry, const QString& Query, const QString& Match = {}) const;
    quint64 Generation() const { return generation_; }
private:
    struct Valued { QMap<QString, QString> values_; std::string id_; };
    Prepared records_;
    QHash<quint64, Valued> valued_;
    quint64 generation_ = 0;
};
}

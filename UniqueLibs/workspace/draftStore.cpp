#include "stdafx.h"
#include "draftStore.hpp"

/// 공통 라이브러리
#include "commonLibs/system/protectedData.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QtEndian>

namespace hc::workspace {
namespace {
constexpr int ItemLimit = 1024 * 1024, FileLimit = 16 * ItemLimit;
constexpr int HeaderSize = 12, CheckSize = 32;
constexpr quint32 Version = 1;

bool validText(const QString& Text) {
    return !Text.isEmpty() && Text.size() <= 128 && !Text.contains(QChar::Null);
}

bool valid(const Draft& Item) {
    return validText(Item.key_.workspace_) && validText(Item.key_.tab_) && validText(Item.key_.kind_) &&
           Item.touched_.isValid() && Item.title_.size() <= 32768;
}

QJsonObject encode(const Draft& Item) {
    return {{"workspace", Item.key_.workspace_}, {"tab", Item.key_.tab_}, {"kind", Item.key_.kind_},
            {"title", Item.title_}, {"touched", Item.touched_.toUTC().toString(Qt::ISODateWithMs)}, {"body", Item.body_}};
}

qsizetype encodedSize(const Draft& Item) {
    auto Bytes = QJsonDocument(encode(Item)).toJson(QJsonDocument::Compact);
    const auto Size = Bytes.size();
    SecureZeroMemory(Bytes.data(), Size);
    return Size;
}

QByteArray check(QByteArrayView Bytes) {
    return QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256);
}
}

QString Draft::Fingerprint() const {
    auto Body = body_;
    for (const auto* Key : {"cursor", "caret", "carets", "insert"}) Body.remove(Key);
    if (auto Input = Body["input"].toObject(); !Input.isEmpty()) {
        auto Fields = Input["fields"].toObject();
        for (auto Field = Fields.begin(); Field != Fields.end(); ++Field) {
            auto Value = Field.value().toObject();
            Value.remove("cursor");
            Field.value() = Value;
        }
        Input["fields"] = Fields;
        Body["input"] = Input;
    }
    auto Bytes = QJsonDocument(Body).toJson(QJsonDocument::Compact);
    const auto Result = QString::fromLatin1(check(Bytes).toHex());
    SecureZeroMemory(Bytes.data(), Bytes.size());
    return Result;
}

DraftStore::DraftStore(QString File, int Days) : file_(std::move(File)), days_(Days) {}

DraftStore::State DraftStore::Load() {
    items_.clear();
    changed_ = false;
    unreadable_ = 0;
    QFile File(file_);
    if (!File.exists()) return state_ = State::Missing;
    unreadable_ = -1;
    state_ = State::Damaged;
    if (!File.open(QIODevice::ReadOnly) || File.size() > FileLimit) return state_;
    const auto Bytes = File.read(FileLimit + 1);
    if (Bytes.size() != File.size() || Bytes.size() <= HeaderSize + CheckSize || !Bytes.startsWith("HCWD") ||
        qFromLittleEndian<quint32>(Bytes.constData() + 4) != Version) return state_;
    // 암호문이 깨진 경우와 다른 PC나 계정이라서 풀 수 없는 경우를 구별한다.
    if (check(QByteArrayView(Bytes).chopped(CheckSize)) != Bytes.last(CheckSize)) return state_;
    const auto Count = qFromLittleEndian<quint32>(Bytes.constData() + 8);
    if (Count > FileLimit / 64) return state_;
    unreadable_ = int(Count);
    auto Plain = hc::system::RevealUserData(Bytes.mid(HeaderSize, Bytes.size() - HeaderSize - CheckSize));
    if (Plain.isEmpty()) return state_ = State::OtherAccount;
    const auto Document = QJsonDocument::fromJson(Plain);
    SecureZeroMemory(Plain.data(), Plain.size());
    if (!Document.isArray() || Document.array().size() != Count) return state_;

    QList<Stored> Items;
    QSet<QStringList> Seen;
    for (const auto& Value : Document.array()) {
        const auto Object = Value.toObject();
        Draft Item{{Object["workspace"].toString(), Object["tab"].toString(), Object["kind"].toString()},
                   Object["title"].toString(), Object["body"].toObject(),
                   QDateTime::fromString(Object["touched"].toString(), Qt::ISODateWithMs).toUTC()};
        const QStringList Key{Item.key_.workspace_, Item.key_.tab_, Item.key_.kind_};
        if (!valid(Item) || !Object["title"].isString() || !Object["body"].isObject() || Seen.contains(Key)) return state_;
        const auto Size = encodedSize(Item);
        if (Size > ItemLimit) return state_;
        Seen.insert(Key);
        Items.append(Stored{std::move(Item), Size});
    }
    items_ = std::move(Items);
    unreadable_ = 0;
    state_ = State::Ready;
    if (!Enabled()) Clear();
    return state_;
}

void DraftStore::SetDays(int Days) {
    days_ = Days;
    if (!Enabled() && !items_.isEmpty()) Clear();
}
bool DraftStore::Put(Draft Value) {
    if (!Enabled() || state_ == State::OtherAccount || state_ == State::Damaged) return false;
    if (!Value.touched_.isValid()) Value.touched_ = QDateTime::currentDateTimeUtc();
    Value.touched_ = Value.touched_.toUTC();
    const auto Size = valid(Value) ? encodedSize(Value) : ItemLimit + 1;
    // 교체할 값은 합계에서 뺀다. 실패해도 옛 내용을 다음 실행에서 되살리지 않는다.
    qsizetype At = items_.size(), Total = Size + 2;
    for (qsizetype I = 0; I < items_.size(); ++I) {
        const auto& Item = items_.at(I);
        if (Item.key_ == Value.key_) At = I;
        else Total += Item.bytes_ + 1;   // 항목 사이 쉼표
    }
    if (Size > ItemLimit || Total + HeaderSize + CheckSize > FileLimit) {
        Remove(Value.key_);
        return false;
    }
    changed_ = true;
    Stored Next{std::move(Value), Size};
    if (At == items_.size()) items_.append(std::move(Next));
    else items_[At] = std::move(Next);
    // 경계에 가까울 때만 실제 DPAPI 머리와 패딩을 포함한 파일 크기를 확인한다.
    if (Total + HeaderSize + CheckSize > FileLimit - 4096) {
        const auto Cipher = encrypted();
        if (Cipher.isEmpty() || HeaderSize + Cipher.size() + CheckSize > FileLimit) {
            items_.removeAt(At);
            if (Cipher.isEmpty()) state_ = State::EncryptFailed;
            return false;
        }
    }
    return true;
}
std::optional<Draft> DraftStore::Get(const DraftKey& Key) const {
    for (const auto& Item : items_) if (Item.key_ == Key) return Item;
    return {};
}
void DraftStore::Touch(const DraftKey& Key) {
    for (auto& Item : items_) {
        if (Item.key_ != Key) continue;
        Item.touched_ = QDateTime::currentDateTimeUtc();
        changed_ = true;
        return;
    }
}
void DraftStore::Remove(const DraftKey& Key) {
    if (items_.removeIf([&](const Draft& Item) { return Item.key_ == Key; })) changed_ = true;
}
void DraftStore::RemoveTab(const QString& Tab) {
    if (items_.removeIf([&](const Draft& Item) { return Item.key_.tab_ == Tab; })) changed_ = true;
}
void DraftStore::RemoveWorkspace(const QString& Workspace) {
    if (items_.removeIf([&](const Draft& Item) { return Item.key_.workspace_ == Workspace; })) changed_ = true;
}
void DraftStore::MoveTab(const QString& Tab, const QString& Workspace) {
    for (auto& Item : items_) {
        if (Item.key_.tab_ != Tab || Item.key_.workspace_ == Workspace) continue;
        Item.key_.workspace_ = Workspace;
        Item.bytes_ = encodedSize(Item);
        changed_ = true;
    }
}
int DraftStore::Count(const QString& Workspace) const {
    if (Workspace.isEmpty()) return int(items_.size());
    return int(std::count_if(items_.begin(), items_.end(), [&](const Draft& Item) { return Item.key_.workspace_ == Workspace; }));
}
QList<Draft> DraftStore::All() const {
    return QList<Draft>(items_.cbegin(), items_.cend());
}
QList<Draft> DraftStore::Expire(const QDateTime& Now, const QStringList& Open) {
    QList<Draft> Expired;
    if (days_ < 0) return Expired;
    const auto Before = Now.toUTC().addDays(-days_);
    items_.removeIf([&](const Draft& Item) {
        if (Item.touched_ > Before || Open.contains(Item.key_.tab_)) return false;
        Expired.append({Item.key_, Item.title_, {}, Item.touched_});
        return true;
    });
    if (!Expired.isEmpty()) changed_ = true;
    return Expired;
}
void DraftStore::Clear() {
    items_.clear();
    changed_ = true;
    state_ = State::Ready;
    unreadable_ = 0;
}
QByteArray DraftStore::encrypted() const {
    QJsonArray Array;
    for (const auto& Item : items_) Array.append(encode(Item));
    auto Plain = QJsonDocument(Array).toJson(QJsonDocument::Compact);
    auto Cipher = hc::system::ProtectUserData(Plain);
    SecureZeroMemory(Plain.data(), Plain.size());
    return Cipher;
}
bool DraftStore::Flush() {
    // 읽지 못한 원본은 사용자가 명시적으로 모두 지우기 전까지 덮어쓰지 않는다.
    if (state_ == State::OtherAccount || state_ == State::Damaged) return false;
    if (!changed_) return true;
    state_ = State::WriteFailed;
    if (items_.isEmpty()) {
        if (QFile::exists(file_) && !QFile::remove(file_)) return false;
        state_ = State::Missing;
        changed_ = false;
        return true;
    }
    for (const auto& Item : std::as_const(items_)) {
        if (!valid(Item) || Item.bytes_ > ItemLimit) return false;
    }
    const auto Cipher = encrypted();
    if (Cipher.isEmpty()) {
        state_ = State::EncryptFailed;
        return false;
    }
    if (HeaderSize + Cipher.size() + CheckSize > FileLimit) return false;
    QByteArray Bytes("HCWD");
    Bytes.resize(HeaderSize);
    qToLittleEndian<quint32>(Version, Bytes.data() + 4);
    qToLittleEndian<quint32>(quint32(items_.size()), Bytes.data() + 8);
    Bytes.append(Cipher);
    Bytes.append(check(Bytes));
    QSaveFile File(file_);
    if (!QDir().mkpath(QFileInfo(file_).absolutePath()) || !File.open(QIODevice::WriteOnly) ||
        File.write(Bytes) != Bytes.size() || !File.commit()) return false;
    changed_ = false;
    state_ = State::Ready;
    return true;
}
}

#include "stdafx.h"
#include "pair.hpp"
#include "identity.hpp"
#include "../storage/computers.hpp"
#include <QDir>

/// 플랫폼/프레임워크 헤더파일
#include <QCborArray>
#include <QCollator>
#include <QFile>
#include <QLockFile>
#include <QScopeGuard>
#include <QUuid>
#include <qt_windows.h>
#include <sddl.h>
#include <wincrypt.h>
#include <algorithm>

namespace hc::remote::pair
{
namespace
{
QCborArray encode(const Pending& R)
{
    const auto& P = R.peer_;
    QCborArray Values{P.id_, P.name_, P.host_, P.user_, P.notify_, P.admin_, R.local_.generation_,
        QCborArray::fromStringList(R.local_.roots_), R.local_.manage_, R.local_.terminal_, R.session_, R.until_};
    if (!R.settings_.isEmpty()) Values.append(R.settings_);
    return Values;
}

bool replacePrivate(const QString& Path, const QByteArray& Data)
{
    DWORD Size = 0;
    GetTokenInformation(GetCurrentProcessToken(), TokenUser, nullptr, 0, &Size);
    QByteArray Buffer(Size, 0);
    if (!Size || !GetTokenInformation(GetCurrentProcessToken(), TokenUser, Buffer.data(), Size, &Size)) return false;
    LPWSTR Sid{};
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(Buffer.data())->User.Sid, &Sid)) return false;
    auto Sddl = std::wstring(L"D:P(A;;FA;;;") + Sid + L")";
    LocalFree(Sid);
    SECURITY_ATTRIBUTES Attributes{sizeof Attributes};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1,
        &Attributes.lpSecurityDescriptor, nullptr)) return false;
    auto Free = qScopeGuard([&] { LocalFree(Attributes.lpSecurityDescriptor); });
    const auto Temp = (Path + QUuid::createUuid().toString()).toStdWString();
    auto Handle = CreateFileW(Temp.c_str(), GENERIC_WRITE, 0, &Attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (Handle == INVALID_HANDLE_VALUE) return false;
    DWORD Count{};
    const bool Ok = WriteFile(Handle, Data.constData(), DWORD(Data.size()), &Count, nullptr)
        && Count == Data.size() && FlushFileBuffers(Handle);
    CloseHandle(Handle);
    const auto Target = Path.toStdWString();
    // Another program of this app or a virus check can be reading the old file.
    for (int Try = 0; Ok && Try < 15; ++Try) {
        if (MoveFileExW(Temp.c_str(), Target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const auto Code = GetLastError();
        if (Code != ERROR_ACCESS_DENIED && Code != ERROR_SHARING_VIOLATION) break;
        Sleep(20);
    }
    DeleteFileW(Temp.c_str());
    return false;
}

QByteArray protect(QByteArray Bytes, bool Save, DWORD* Error = nullptr)
{
    DATA_BLOB Input{DWORD(Bytes.size()), reinterpret_cast<BYTE*>(Bytes.data())}, Output{};
    if (!(Save ? CryptProtectData(&Input, L"HC-Pair/v1", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output)
        : CryptUnprotectData(&Input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output))) {
        if (Error) *Error = GetLastError();
        return {};
    }
    QByteArray Result(reinterpret_cast<const char*>(Output.pbData), Output.cbData);
    SecureZeroMemory(Output.pbData, Output.cbData);
    LocalFree(Output.pbData);
    return Result;
}

// A damaged or busy file is not foreign. It stays where it is.
bool foreign(const QString& Path)
{
    QFile File(Path);
    if (!File.open(QIODevice::ReadOnly) || File.size() > (8 << 20)) return false;
    DWORD Error = ERROR_SUCCESS;
    auto Plain = protect(File.readAll(), false, &Error);
    SecureZeroMemory(Plain.data(), Plain.size());
    return Error == DWORD(NTE_BAD_KEY_STATE);
}

bool setAside(const QString& Path)
{
    const auto From = Path.toStdWString();
    for (int N = 1; N < 100; ++N) {
        const auto To = From + L".other-pc" + (N > 1 ? L"-" + std::to_wstring(N) : L"");
        if (MoveFileExW(From.c_str(), To.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    return false;
}
}

bool Foreign(const QString& Directory)
{
    return !Directory.isEmpty() && foreign(QDir(Directory).filePath("pc.identity"));
}

bool SetAsideForeign(const QString& Directory)
{
    const QDir Folder(Directory);
    const auto Own = Folder.filePath("pc.identity"), Settings = Folder.filePath("peer.ini");
    if (!Foreign(Directory)) return false;
    // The identity goes last, so an interrupted change is found again.
    return (!QFile::exists(Settings) || setAside(Settings)) && setAside(Own);
}

Identity::~Identity()
{
    for (auto* Bytes : {&host_, &notify_})
        if (Bytes->isDetached()) SecureZeroMemory(Bytes->data(), Bytes->size());
}

bool Identity::Save(const QString& Directory) const
{
    const auto& P = public_;
    if (Directory.isEmpty() || !P.Valid() || host_.isEmpty() || notify_.isEmpty()) return false;
    auto Raw = QCborValue(QCborArray{"HC-Identity/v1", P.id_, P.name_, P.host_, P.user_, P.notify_, P.admin_, host_, notify_}).toCbor();
    auto Bytes = protect(Raw, true);
    SecureZeroMemory(Raw.data(), Raw.size());
    return !Bytes.isEmpty() && replacePrivate(QDir(Directory).filePath("pc.identity"), Bytes);
}

std::optional<Identity> Identity::Load(const QString& Directory)
{
    QFile File(QDir(Directory).filePath("pc.identity"));
    if (Directory.isEmpty() || !File.open(QIODevice::ReadOnly) || File.size() > 65536) return {};
    auto Raw = protect(File.readAll(), false);
    auto V = QCborValue::fromCbor(Raw).toArray();
    SecureZeroMemory(Raw.data(), Raw.size());
    if (V.size() != 9 || V[0] != QCborValue("HC-Identity/v1")) return {};
    Identity I{{V[1].toByteArray(), V[2].toString(), V[3].toByteArray(), V[4].toByteArray(),
        V[5].toByteArray(), V[6].toByteArray()}, V[7].toByteArray(), V[8].toByteArray()};
    if (!I.public_.Valid() || I.host_.isEmpty() || I.notify_.isEmpty()) return {};
    return I;
}

Registry::Registry(QString File) : file_(std::move(File))
{
    // Nobody registered with another PC may enter this one, so the list is empty.
    // The file of that PC makes way when the first PC registers here.
    if (foreign(file_)) {
        foreign_ = valid_ = true;
        return;
    }
    QFile Input(file_);
    if (!Input.exists()) {
        valid_ = true;
        return;
    }
    if (!Input.open(QIODevice::ReadOnly) || Input.size() > (8 << 20)) return;
    const auto Bytes = protect(Input.readAll(), false);
    Input.close();
    auto Values = QCborValue::fromCbor(Bytes).toArray();
    if (Values.isEmpty() || Values.takeFirst() != QCborValue("HC-Pair/v1")) return;
    QList<Pending> Active;
    for (auto Value : std::as_const(Values)) {
        auto A = Value.toArray();
        if (A.size() != 12 && A.size() != 13) return;
        Pending R{{A[0].toByteArray(), A[1].toString(), A[2].toByteArray(), A[3].toByteArray(),
            A[4].toByteArray(), A[5].toByteArray()}, {A[6].toInteger(), {}, A[8].toBool(), A[9].toBool()},
            A[10].toByteArray(), A[11].toInteger()};
        if (A.size() == 13) R.settings_ = A[12].toByteArray();
        for (auto Root : A[7].toArray()) R.local_.roots_.append(Root.toString());
        if (!R.peer_.Valid() || R.local_.Summary().isEmpty() || encode(R) != A) return;
        if (!R.until_ && R.session_.isEmpty()) Active.append(R);
    }
    if (Active.size() != Values.size()) valid_ = save(Active);
    else {
        records_ = Active;
        valid_ = true;
    }
}

bool Registry::save(const QList<Pending>& Next)
{
    QCborArray Values{"HC-Pair/v1"};
    for (const auto& R : Next) Values.append(encode(R));
    auto Bytes = protect(QCborValue(Values).toCbor(), true);
    if (Bytes.isEmpty() || Bytes.size() > (8 << 20) || (foreign_ && !setAside(file_))) return false;
    foreign_ = false;
    if (!replacePrivate(file_, Bytes)) return false;
    records_ = Next;
    return true;
}

bool Registry::Stage(const Pending& Record, qint64 Now)
{
    std::lock_guard Guard(lock_);
    if (!valid_ || !Record.peer_.Valid() || Record.local_.Summary().isEmpty() || Record.session_.size() < 32
        || Now < 0 || Record.until_ <= Now || Record.until_ - Now > 600000) return false;
    auto Next = records_;
    Next.removeIf([&](const Pending& R) { return R.until_ && (R.until_ <= Now || R.peer_.id_ == Record.peer_.id_); });
    for (const auto& R : Next)
        if (R.peer_.user_ == Record.peer_.user_ || R.peer_.notify_ == Record.peer_.user_
            || R.peer_.user_ == Record.peer_.notify_ || R.peer_.notify_ == Record.peer_.notify_) {
            if (R.peer_.id_ != Record.peer_.id_ || R.peer_.user_ == Record.peer_.user_) return false;
        }
    Next.append(Record);
    return save(Next);
}

bool Registry::Authenticate(QByteArrayView Id, QByteArrayView UserKey, QByteArrayView Session,
    bool SignatureVerified, qint64 Now)
{
    std::unique_lock Guard(lock_);
    if (!valid_ || !SignatureVerified || Session.size() < 32 || Session.size() > 64 || Now < 0) return false;
    auto Next = records_;
    for (auto& R : Next) {
        if (Id != R.peer_.id_ || UserKey != R.peer_.user_ || Session == R.session_) continue;
        if (!R.until_) return true;
        if (Now >= R.until_) return false;
        Pending Activated = R;
        Activated.until_ = 0;
        Activated.session_.clear();
        Next.removeIf([&](const Pending& Old) { return Old.peer_.id_ == Id; });
        Next.append(Activated);
        if (!save(Next)) return false;
        auto Old = watchers_.take(Id.toByteArray());
        Guard.unlock();
        Old.request_stop();
        return true;
    }
    return false;
}

bool Registry::Expire(qint64 Now)
{
    std::lock_guard Guard(lock_);
    auto Next = records_;
    return valid_ && (!Next.removeIf([&](const Pending& R) { return R.until_ && Now >= R.until_; }) || save(Next));
}

std::stop_token Registry::Watch(const QByteArray& Id, const QByteArray& Key, qint64 Generation)
{
    std::lock_guard Guard(lock_);
    for (const auto& R : std::as_const(records_))
        if (valid_ && !R.until_ && R.peer_.id_ == Id && R.peer_.user_ == Key && R.local_.generation_ == Generation)
            return watchers_[Id].get_token();
    return {};
}

bool Registry::Restrict(QByteArrayView Id, const Policy& Reduced)
{
    std::unique_lock Guard(lock_);
    if (!valid_ || Reduced.Summary().isEmpty()) return false;
    auto Next = records_;
    Next.removeIf([&](const Pending& R) { return R.peer_.id_ == Id && R.until_; });
    for (auto& R : Next) {
        if (R.peer_.id_ != Id) continue;
        auto& P = R.local_;
        if (P.generation_ >= Reduced.generation_ || (Reduced.manage_ && !P.manage_)
            || (Reduced.terminal_ && !P.terminal_)) return false;
        if (P.roots_ != QStringList{"*"})
            for (const auto& Root : Reduced.roots_) if (!P.roots_.contains(Root)) return false;
        P = Reduced;
        if (!save(Next)) return false;
        auto Old = watchers_.take(Id.toByteArray());
        Guard.unlock();
        Old.request_stop();
        return true;
    }
    return false;
}

QList<Pending> Registry::Registrations() const
{
    std::lock_guard Guard(lock_);
    QList<Pending> Result;
    for (const auto& R : records_) if (valid_ && !R.until_) Result.append(R);
    return Result;
}

bool Registry::Configure(const Pending& Expected, const Policy& Local, const QByteArray& Settings)
{
    std::unique_lock Guard(lock_);
    if (!valid_ || Local.Summary().isEmpty() || Local.generation_ <= Expected.local_.generation_
        || Settings.size() > 262144) return false;
    auto Next = records_;
    Next.removeIf([&](const Pending& R) { return R.peer_.id_ == Expected.peer_.id_ && R.until_; });
    for (auto& R : Next) {
        if (R.peer_ != Expected.peer_ || R.local_.generation_ != Expected.local_.generation_) continue;
        R.local_ = Local;
        R.settings_ = Settings;
        if (!save(Next)) return false;
        auto Old = watchers_.take(Expected.peer_.id_);
        Guard.unlock();
        Old.request_stop();
        return true;
    }
    return false;
}

bool Registry::Revoke(QByteArrayView Id)
{
    std::unique_lock Guard(lock_);
    auto Next = records_;
    if (!valid_ || !Next.removeIf([&](const Pending& R) { return R.peer_.id_ == Id; }) || !save(Next)) return false;
    auto Old = watchers_.take(Id.toByteArray());
    Guard.unlock();
    Old.request_stop();
    return true;
}

std::optional<Pending> Registry::Active(QByteArrayView Id) const
{
    std::lock_guard Guard(lock_);
    for (const auto& R : records_)
        if (valid_ && !R.until_ && R.peer_.id_ == Id) return R;
    return {};
}
}

namespace hc::remote::peer
{
namespace
{
bool validId(const QString& Id)
{
    return !QUuid(Id).isNull() && QUuid(Id).toString(QUuid::WithoutBraces) == Id;
}

bool valid(const Computer& C, const QByteArray& Secret)
{
    return validId(C.id_) && C.user_.size() == 16 && C.port_ && !C.name_.isEmpty() && C.name_.size() <= 128
        && !C.host_.trimmed().isEmpty() && C.host_.size() <= 255 && !C.host_.contains(QChar::Null)
        && !C.pin_.isEmpty() && C.pin_.size() <= 8192 && !C.pin_.contains('\0')
        && !Secret.isEmpty() && Secret.size() <= 16384 && !Secret.contains('\0');
}

QString path(const QString& Config, const QString& Id)
{
    return QDir(Config).filePath(Id + ".hc-peer");
}
}

static bool saveComputer(const QString& Config, const Computer& C, const QByteArray& Private)
{
    if (Config.isEmpty() || !valid(C, Private)) return false;
    auto Raw = QCborValue(QCborArray{"HC-Computer/v1", C.id_, C.name_, C.host_, C.port_, C.pin_, C.user_, Private,
        C.automatic_, C.visible_, C.notify_}).toCbor();
    auto Bytes = pair::protect(Raw, true);
    SecureZeroMemory(Raw.data(), Raw.size());
    return !Bytes.isEmpty() && pair::replacePrivate(path(Config, C.id_), Bytes);
}

bool SaveComputer(const QString& Config, const Computer& C, const QByteArray& Private)
{
    if (Config.isEmpty() || !validId(C.id_)) return false;
    QLockFile Lock(path(Config, C.id_) + ".lock");
    return Lock.tryLock(1000) && saveComputer(Config, C, Private);
}

bool ForgetComputer(const QString& Config, const QString& Id)
{
    if (Config.isEmpty() || !validId(Id)) return false;
    QLockFile Lock(path(Config, Id) + ".lock");
    if (!Lock.tryLock(1000)) return false;
    return !Config.isEmpty() && validId(Id) && QFile::remove(path(Config, Id));
}

// Kept out of the public header. The broker never sends the secret over IPC.
std::optional<Computer> loadComputer(const QString& Config, const QString& Id, QByteArray* Private)
{
    if (Config.isEmpty() || !validId(Id)) return {};
    QFile File(path(Config, Id));
    if (!File.open(QIODevice::ReadOnly) || File.size() > 65536) return {};
    auto Data = pair::protect(File.readAll(), false);
    auto V = QCborValue::fromCbor(Data).toArray();
    SecureZeroMemory(Data.data(), Data.size());
    if ((V.size() != 8 && V.size() != 11) || V[0] != QCborValue("HC-Computer/v1") || V[1].toString() != Id) return {};
    Computer C{Id, V[2].toString(), V[3].toString(), quint16(V[4].toInteger()), V[5].toByteArray(), V[6].toByteArray()};
    if (V.size() == 11) {
        C.automatic_ = V[8].toBool();
        C.visible_ = V[9].toBool();
        C.notify_ = V[10].toByteArray();
    }
    auto Secret = V[7].toByteArray();
    auto Wipe = qScopeGuard([&] { SecureZeroMemory(Secret.data(), Secret.size()); });
    if (!valid(C, Secret)) return {};
    if (Private) *Private = std::move(Secret);
    return C;
}

bool UpdateComputerAddress(const QString& Config, const QString& Id, const QByteArray& NotifyKey,
    const QString& Host, quint16 Port)
{
    if (Config.isEmpty() || !validId(Id) || NotifyKey.isEmpty()) return false;
    QLockFile Lock(path(Config, Id) + ".lock");
    if (!Lock.tryLock(1000)) return false;
    QByteArray Secret;
    auto Wipe = qScopeGuard([&] { SecureZeroMemory(Secret.data(), Secret.size()); });
    auto Entry = loadComputer(Config, Id, &Secret);
    if (!Entry || Entry->notify_ != NotifyKey) return false;
    Entry->host_ = Host;
    Entry->port_ = Port;
    return saveComputer(Config, *Entry, Secret);
}

QList<Computer> Computers(const QString& Config)
{
    QList<Computer> Result;
    if (!Config.isEmpty())
        for (auto Name : QDir(Config).entryList({"*.hc-peer"}, QDir::Files | QDir::NoSymLinks))
            if (auto C = loadComputer(Config, Name.chopped(8), nullptr)) Result.append(*C);
    // The files carry no order. Every list, menu and tree shows the PCs by name.
    QCollator Order;
    Order.setNumericMode(true);
    Order.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(Result.begin(), Result.end(), [&](const Computer& A, const Computer& B) {
        const int By = Order.compare(A.name_, B.name_);
        return By ? By < 0 : A.id_ < B.id_;
    });
    return Result;
}
}

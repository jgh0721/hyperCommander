#include "stdafx.h"
#include "jobs.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QRegularExpression>

namespace hc::remote::peer
{
namespace
{
constexpr int Maximum = 16384;
constexpr int Budget = 16 * 1024 * 1024;

bool parts(const QStringList& Parts)
{
    if (Parts.size() > 128) return false;
    for (const auto& S : Parts) {
        if (!S.isValidUtf16() || S.isEmpty() || S.size() > 255 || S.endsWith('.') || S.endsWith(' ')) return false;
        for (auto C : S) if (C.unicode() < 32 || QStringView(u"\\/:*?\"<>|").contains(C)) return false;
    }
    return true;
}

bool append(QList<Path>& Paths, const QCborArray& Source)
{
    if (Source.isEmpty() || Paths.size() + Source.size() > Maximum) return false;
    for (const auto& Value : Source) {
        auto P = Path::Parse(Value.toMap());
        if (!P || P->segments_.isEmpty()) return false;
        Paths.append(*P);
    }
    return true;
}

struct Rule
{
    const char* op_;
    bool destination_, archiveSource_;
    int minimum_, maximum_;
    QList<int> keys_;
};

std::optional<JobSpec> validate(QCborMap M, QList<Path> Sources, const QByteArray& Digest)
{
    // 1 version, 2 operation UUID, 3 operation, 4 sources, 5 destination
    // 6 conflict, 7 delete mode, 8 preserveTime, 9 verifySha256, 10 format,
    // 11 preservePaths, 12 separateFolders, 13 includePattern,
    // 14 archive settings, 15 new name of a single copied or moved item,
    // 16 write every file to the disk before the next one,
    // 17 take everything from this "job.stage" folder instead of a list of sources,
    // 18 remove each source once it is in the archive
    static const Rule Rules[] = {
        {"copy", true, true, 1, Maximum, {6, 8, 9, 13, 15, 16}},
        {"move", true, false, 1, Maximum, {6, 8, 9, 13, 15, 16}},
        {"delete", false, false, 1, Maximum, {7}},
        {"recycle", false, false, 1, Maximum, {7}},
        {"rename", true, false, 1, 1, {}},
        {"mkdir", true, false, 0, 0, {}},
        {"createArchive", true, false, 1, Maximum, {6, 10, 11, 12, 13, 14}},
        {"addArchive", true, true, 0, Maximum, {6, 17, 18}},
        {"removeArchive", false, true, 1, Maximum, {}},
        {"extract", true, true, 1, Maximum, {6, 8, 11, 12, 13, 16}},
        {"hash", false, true, 1, Maximum, {}},
        {"size", false, true, 1, Maximum, {}}
    };
    if (M.take(1).toInteger() != 1) return {};
    JobSpec J;
    J.operationId_ = M.take(2).toString();
    J.op_ = M.take(3).toString();
    if (!ValidId(J.operationId_)) return {};
    auto R = std::find_if(std::begin(Rules), std::end(Rules), [&](const Rule& R) { return J.op_ == R.op_; });
    if (R == std::end(Rules) || Sources.size() < R->minimum_ || Sources.size() > R->maximum_) return {};
    for (const auto& Source : Sources) if (!R->archiveSource_ && !Source.hops_.isEmpty()) return {};
    if (R->destination_) {
        J.destination_ = Path::Parse(M.take(5).toMap());
        // Only adding to an archive names a folder inside it.
        if (!J.destination_ || J.destination_->hops_.size() > (J.op_ == "addArchive" ? 1 : 0)
            || ((J.op_ == "rename" || J.op_ == "mkdir" || J.op_ == "createArchive") && J.destination_->segments_.isEmpty())) return {};
    }
    if (J.op_ == "createArchive" && !M.contains(10)) return {};
    if (J.op_ == "addArchive" && (Sources.isEmpty() != M.contains(17) || (M.contains(17) && M.contains(18)))) return {};
    for (const auto& K : M.keys()) {
        auto I = K.toInteger();
        if (I < 6 || I > 18 || !R->keys_.contains(int(I))) return {};
        auto V = M.value(K);
        auto S = V.toString();
        switch (I) {
        case 6:
            if (S != "ask" && S != "replace" && S != "skip" && S != "number") return {};
            break;
        case 7:
            if (S != (J.op_ == "delete" ? "permanent" : "recycle")) return {};
            break;
        case 10: {
            static const QRegularExpression Format(QStringLiteral("\\A[a-z0-9][a-z0-9_-]{0,31}\\z"));
            if (!Format.match(S).hasMatch()) return {};
            break;
        }
        case 14: {
            // The job body never carries a password, executable, or settings path.
            if (!V.isMap()) return {};
            auto Settings = V.toMap();
            for (auto Key : Settings.keys()) {
                auto N = Key.toInteger(-1);
                auto Field = Settings.value(Key);
                if (N < 1 || N > 19) return {};
                if (N == 16) {
                    if (!Field.isString() || Field.toString().size() > 128 || Field.toString().contains(QChar::Null)) return {};
                } else if (N <= 7 || N == 11 || N == 15 || N == 18) {
                    auto Number = Field.toInteger(-1);
                    if (Number < 0 || (N != 3 && N != 7 && N != 18 && Number > INT_MAX)) return {};
                } else if (!Field.isBool()) return {};
            }
            if (Settings.value(9).toBool() && !Settings.value(8).toBool()) return {};
            break;
        }
        case 15:
            if (Sources.size() != 1 || !V.isString() || S == "." || S == ".." || !parts({S})) return {};
            break;
        case 17:
            if (!V.isString() || !ValidId(S)) return {};
            break;
        case 13:
            if (S.isEmpty() || S.toUtf8().size() > 1024 || S.split(';').size() > 64) return {};
            for (const auto& P : S.split(';')) {
                if (P.isEmpty() || P == "." || P == "..") return {};
                for (auto C : P) if (C.unicode() < 32 || QStringView(u"\\/:\"<>|").contains(C)) return {};
            }
            break;
        default: if (!V.isBool()) return {};
        }
    }
    J.sources_ = std::move(Sources);
    J.options_ = M;
    J.digest_ = Digest;
    return J;
}
}

QCborMap Path::Fields() const
{
    QCborMap M{{1, root_}, {2, QCborArray::fromStringList(segments_)}};
    if (!hops_.isEmpty()) M.insert(3, QCborArray::fromStringList(hops_));
    if (!expected_.isEmpty()) M.insert(4, expected_);
    return M;
}

std::optional<Path> Path::Parse(const QCborMap& M)
{
    auto Root = M.value(1).toInteger(-1);
    if (Root < 0 || Root >= 64 || !M.value(2).isArray()) return {};
    Path P;
    P.root_ = int(Root);
    for (auto V : M.value(2).toArray()) P.segments_ << V.toString();
    for (auto V : M.value(3).toArray()) P.hops_ << V.toString();
    P.expected_ = M.value(4).toByteArray();
    if (P.expected_.size() > 256 || !parts(P.segments_) || P.hops_.size() > 8 || P.Fields() != M) return {};
    for (const auto& Hop : P.hops_) if (P.segments_.isEmpty() || !parts(Hop.split('/'))) return {};
    auto Bytes = Encode(M);
    if (Bytes.isEmpty() || Bytes.size() > MaxPath) return {};
    return P;
}

bool JobSpec::Valid() const
{
    if (digest_.size() != 32 || sources_.size() > Maximum) return false;
    for (auto Key : options_.keys()) if (Key.toInteger() < 6) return false;
    auto Header = options_;
    Header.insert(1, 1);
    Header.insert(2, operationId_);
    Header.insert(3, op_);
    if (destination_) Header.insert(5, destination_->Fields());
    qsizetype Size = Encode(Header).size();
    if (!Size || Size > MaxBody) return false;
    for (const auto& P : sources_) {
        auto M = P.Fields();
        if (P.segments_.isEmpty() || !Path::Parse(M)) return false;
        Size += Encode(M).size();
        if (Size > Budget) return false;
    }
    return validate(Header, sources_, digest_).has_value();
}

std::optional<JobSpec> JobSpec::Parse(const QByteArray& Body)
{
    auto M = Decode(Body);
    if (!M) return {};
    QList<Path> Paths;
    if (M->contains(4) && !append(Paths, M->take(4).toArray())) return {};
    return validate(*M, std::move(Paths), QCryptographicHash::hash(Body, QCryptographicHash::Sha256));
}

bool Batches::Append(int Number, const QByteArray& Body)
{
    if (closed_) return false;
    closed_ = true;
    if (Number != next_ || next_ >= 256 || Body.size() > Budget - bytes_) return false;
    auto M = Decode(Body);
    if (!M || M->size() != 1 || !append(paths_, M->value(1).toArray())) return false;
    hash_.addData(Body);
    bytes_ += Body.size();
    ++next_;
    closed_ = false;
    return true;
}

std::optional<JobSpec> Batches::Finish(const QByteArray& Header, int Count, const QByteArray& Hash)
{
    if (std::exchange(closed_, true) || !next_ || Count != paths_.size() || Hash != hash_.result()
        || Header.size() > Budget - bytes_) return {};
    auto M = Decode(Header);
    if (!M || M->contains(4)) return {};
    return validate(*M, std::move(paths_), QCryptographicHash::hash(Header + Hash, QCryptographicHash::Sha256));
}
}

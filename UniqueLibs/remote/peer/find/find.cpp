#include "stdafx.h"
#include "find.hpp"
#include "../view/source.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "UniqueLibs/document/search/core/textSearchMatcher.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "commonLibs/remote/client/find.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace hc::remote::peer
{
namespace
{
using namespace policy;
using storage::ErrorCategory;
using view::Fail;
using namespace hc::remote::find;
constexpr qint64 FileLimit = 32LL * 1024 * 1024;
// A pattern from another PC may not hold a worker with endless backtracking.
const auto Bounded = QStringLiteral("(*LIMIT_MATCH=1000000)(*LIMIT_DEPTH=4000)");

QList<QRegularExpression> patterns(const QString& Text, bool& Valid)
{
    QList<QRegularExpression> Result;
    for (const auto& Part : Text.split(QRegularExpression("[;,]"), Qt::SkipEmptyParts)) {
        if (Part.trimmed().isEmpty()) continue;
        QRegularExpression Rule(Bounded + QRegularExpression::wildcardToRegularExpression(Part.trimmed(),
            QRegularExpression::NonPathWildcardConversion), QRegularExpression::CaseInsensitiveOption);
        Valid = Valid && Rule.isValid() && Result.size() < 64;
        if (!Valid) return {};
        Result << Rule;
    }
    return Result;
}

struct Walk
{
    const Authority& auth_;
    const Principal& who_;
    std::stop_token stop_;
    const Options::Publish& emit_;
    quint64 id_;
    int limit_ = 0;
    qint64 budget_ = 0;
    int reason_ = Whole;
    qint64 checked_ = 0, found_ = 0, denied_ = 0;
    QElapsedTimer clock_, beat_;
    QCborArray rows_;
    qsizetype bytes_ = 0;
    bool lost_ = false;

    bool Running() const { return !lost_ && !stop_.stop_requested() && reason_ == Whole; }
    bool Flush()
    {
        if (!rows_.isEmpty() && !emit_({{1, "fs.find"}, {2, std::exchange(rows_, {})}})) lost_ = true;
        bytes_ = 0;
        return !lost_;
    }
    // Reports while nothing is found too: a silent request would end at its timeout.
    bool Tick()
    {
        if (!Running()) return false;
        if (clock_.elapsed() > budget_) { reason_ = Time; return false; }
        if (beat_.elapsed() < 250) return true;
        beat_.restart();
        if (!Flush()) return false;
        if (!emit_({{1, "fs.progress"}, {2, checked_}, {3, found_}})) lost_ = true;
        return !lost_;
    }
    bool Add(QCborArray Row, qsizetype Size)
    {
        rows_.append(std::move(Row));
        bytes_ += Size;
        ++found_;
        if ((rows_.size() >= 128 || bytes_ >= 48 * 1024) && !Flush()) return false;
        if (found_ >= limit_) reason_ = Count;
        return Running();
    }
    Frame Done()
    {
        if (stop_.stop_requested() || lost_ || !Flush()) return Fail(id_, "cancel", ErrorCategory::Cancelled);
        return {Kind::Response, id_, 0, 0, Encode({{1, reason_}, {2, checked_}, {3, denied_}})};
    }

    // Nearest folders first. Visit gets the parent, the relative name and the entry, and says whether to go in.
    template<class Visitor>
    bool Entries(const Path& Root, Visitor Visit)
    {
        std::deque<QStringList> Folders{QStringList{}};
        bool First = true;
        while (!Folders.empty() && Tick()) {
            const auto Below = std::move(Folders.front());
            Folders.pop_front();
            Path At{Root.root_, Root.segments_ + Below};
            auto Folder = auth_.Resolve(who_, At, Intent::List);
            if (!Folder) {
                if (First) return false;
                ++denied_;
                continue;
            }
            First = false;
            auto Cursor = storage::NativeDirectoryCursor(Folder->object_, {storage::LocatorKind::Local, Folder->actual_.toStdString()});
            storage::OperationContext Context;
            Context.workerRead_ = true;
            Context.stopToken_ = stop_;
            for (bool More = bool(Cursor); More && Tick();) {
                auto Page = Cursor->Next(256, Context).get();
                if (!Page.HasValue()) { ++denied_; break; }
                More = !Page.Value().end_;
                for (const auto& Item : Page.Value().entries_) {
                    if (Folder->stop_.stop_requested()) lost_ = true;
                    if (!Tick()) return true;
                    const auto Name = QString::fromStdString(Item.name_);
                    if (!paths::component(Name, true) || !Name.isValidUtf16()) continue;
                    ++checked_;
                    const bool Directory = Item.attributes_ & FILE_ATTRIBUTE_DIRECTORY;
                    if (Visit(Below, Name, Item, Directory) && Directory
                        && !(Item.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) && At.segments_.size() < 200) {
                        // A tree wider than this is reported as unfinished instead of growing without bound.
                        if (Folders.size() >= 200000) { reason_ = Count; return true; }
                        Folders.push_back(Below + QStringList{Name});
                    }
                }
            }
        }
        return true;
    }
};

QString relativeName(const QStringList& Below, const QString& Name)
{
    return Below.isEmpty() ? Name : Below.join('/') + '/' + Name;
}

Frame Names(Walk& W, const Path& Root, const QCborMap& Args)
{
    const auto Text = Args.value(3).toString().trimmed();
    const auto Flags = Args.value(4).toInteger();
    QSet<QString> Excluded;
    for (const auto& Name : Args.value(5).toArray()) Excluded.insert(Name.toString().toCaseFolded());
    if (Text.isEmpty() || Text.size() > 256 || Excluded.size() > 256)
        return Fail(W.id_, "file.range", ErrorCategory::InvalidRequest);
    // Same rule as the filter of the local tree: a wildcard matches the whole name.
    QRegularExpression Wildcard;
    if (Text.contains('*') || Text.contains('?'))
        Wildcard = QRegularExpression(Bounded + QRegularExpression::wildcardToRegularExpression(Text),
            QRegularExpression::CaseInsensitiveOption);
    if (!Wildcard.isValid()) return Fail(W.id_, "file.range", ErrorCategory::InvalidRequest);
    const bool Hidden = Flags & ShowHidden;
    const bool Known = W.Entries(Root, [&](const QStringList& Below, const QString& Name, const storage::EntrySnapshot& Item, bool Directory) {
        if (!Hidden && (Item.attributes_ & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM) || Excluded.contains(Name.toCaseFolded())))
            return false;
        if (Wildcard.pattern().isEmpty() ? Name.contains(Text, Qt::CaseInsensitive) : Wildcard.match(Name).hasMatch()) {
            const auto Relative = relativeName(Below, Name);
            W.Add({Relative, Directory ? 2 : 1, qint64(Item.size_), qint64(Item.modifiedUtcMs_), qint64(Item.attributes_)}, Relative.size() * 3 + 32);
        }
        return true;
    });
    return Known ? W.Done() : Fail(W.id_, "file.missing", ErrorCategory::NotFound);
}

Frame Lines(Walk& W, const Path& Root, const QCborMap& Args)
{
    const auto Query = Args.value(3).toString();
    const auto Flags = Args.value(4).toInteger();
    const bool Regex = Flags & RegularExpression;
    bool Valid = !Query.isEmpty() && Query.size() <= 4096 && Args.value(6).toString().size() <= 4096
        && Args.value(7).toString().size() <= 4096;
    const auto Include = patterns(Args.value(6).toString(), Valid), Exclude = patterns(Args.value(7).toString(), Valid);
    document::search::Matcher Match(Regex ? Bounded + Query : Query, {Regex, bool(Flags & CaseSensitive)});
    if (!Valid || !Match.Error().isEmpty()) return Fail(W.id_, "file.range", ErrorCategory::InvalidRequest);
    const auto Any = [](const QList<QRegularExpression>& Rules, const QString& Relative, const QString& Name) {
        return std::any_of(Rules.begin(), Rules.end(), [&](const auto& R) { return R.match(Relative).hasMatch() || R.match(Name).hasMatch(); });
    };
    const auto Read = [&](const Path& At, const QString& Relative) {
        auto Item = W.auth_.Resolve(W.who_, At, Intent::Read);
        LARGE_INTEGER Size{};
        if (!Item || Item->directory_ || !GetFileSizeEx(Item->object_, &Size)) { ++W.denied_; return; }
        view::Source File{*Item, W.stop_, Size.QuadPart};
        if (File.size_ > FileLimit) { ++W.denied_; return; }
        QByteArray Bytes(std::min<qint64>(File.size_, 8192), Qt::Uninitialized);
        if (!File.Read(0, Bytes)) { ++W.denied_; return; }
        if (!Bytes.startsWith("\xff\xfe") && !Bytes.startsWith("\xfe\xff") && Bytes.contains('\0')) return;
        if (Bytes.size() < File.size_) {
            Bytes.resize(File.size_);
            if (!File.Read(0, Bytes)) { ++W.denied_; return; }
        }
        auto Decoded = document::DecodeDocumentText(Bytes);
        Bytes = {};
        if (!Decoded.HasValue()) { ++W.denied_; return; }
        const document::search::TextMap Text(std::move(Decoded.Value().text_));
        const auto& Original = Text.Original();
        const auto Part = [&](qint64 Start, qint64 End) {
            // A cut may fall inside a surrogate pair, which the wire format refuses.
            return QString::fromUtf8(QStringView(Original).mid(Start, End - Start).toUtf8());
        };
        Match.Start(Text);
        while (auto Hit = Match.Next()) {
            if (!W.Tick()) return;
            const auto Begin = Hit->range_.start_, End = Begin + Hit->range_.length_;
            const auto Before = Part(std::max<qint64>(0, Begin - 100), Begin), Found = Part(Begin, std::min(End, Begin + 500)),
                After = Part(End, std::min<qint64>(Original.size(), End + 160));
            if (!W.Add({Relative, Hit->line_, Hit->column_, Before, Found, After, Begin, Hit->range_.length_},
                (Relative.size() + Before.size() + Found.size() + After.size()) * 3 + 64)) return;
        }
        if (!Match.Error().isEmpty()) ++W.denied_;
    };
    const bool Known = W.Entries(Root, [&](const QStringList& Below, const QString& Name, const storage::EntrySnapshot& Item, bool Directory) {
        const auto Relative = relativeName(Below, Name);
        if (Directory) return (Flags & Recursive) && !Any(Exclude, Relative + '/', Name) && !Any(Exclude, Relative, Name);
        // Opening a file that only exists in the cloud would download it.
        if (Item.attributes_ & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) return false;
        if ((!Include.isEmpty() && !Any(Include, Relative, Name)) || Any(Exclude, Relative, Name)) return false;
        Read({Root.root_, Root.segments_ + Below + QStringList{Name}}, Relative);
        return false;
    });
    return Known ? W.Done() : Fail(W.id_, "file.missing", ErrorCategory::NotFound);
}

// The folder itself first, then every folder above it inside the granted root.
Frame Above(Walk& W, const Path& Root)
{
    const auto Json = [&](const Path& Folder, const QString& Leaf, qint64* Modified) -> QJsonObject {
        auto Item = W.auth_.Resolve(W.who_, {Folder.root_, Folder.segments_ + QStringList{".multiroot", Leaf}}, Intent::Read);
        LARGE_INTEGER Size{};
        FILE_BASIC_INFO Basic{};
        if (!Item || Item->directory_ || !GetFileSizeEx(Item->object_, &Size) || Size.QuadPart > 4 * 1024 * 1024
            || !GetFileInformationByHandleEx(Item->object_, FileBasicInfo, &Basic, sizeof Basic)) return {};
        *Modified = Basic.LastWriteTime.QuadPart / 10000 - 11644473600000LL;
        QByteArray Bytes(Size.QuadPart, Qt::Uninitialized);
        if (!view::Source{*Item, W.stop_, Size.QuadPart}.Read(0, Bytes)) return {};
        return QJsonDocument::fromJson(Bytes).object();
    };
    if (!W.auth_.Resolve(W.who_, Root, Intent::Inspect)) return Fail(W.id_, "file.missing", ErrorCategory::NotFound);
    for (int Up = 0; Up <= Root.segments_.size() && W.Tick(); ++Up) {
        const Path Folder{Root.root_, Root.segments_.first(Root.segments_.size() - Up)};
        ++W.checked_;
        qint64 Time = 0;
        if (auto State = Json(Folder, "hypereditor.json", &Time); !State.isEmpty()) {
            const auto Saved = QDateTime::fromString(State.value("savedAt").toString(), Qt::ISODate);
            W.Add({Up, int(Editor), Saved.isValid() ? std::max<qint64>(0, Saved.toMSecsSinceEpoch()) : 0, State.value("documents").toArray().size()}, 64);
        } else if (State = Json(Folder, "workspace.json", &Time); State.value("schema").toInt() == 1)
            W.Add({Up, int(MultiRoot), std::max<qint64>(0, Time), State.value("documents").toArray().size()}, 64);
    }
    return W.Done();
}

// Two at a time per connection, so that a search never takes the slots of folder reads and saves.
struct Gate
{
    std::mutex mutex_;
    std::condition_variable_any free_;
    QHash<QByteArray, int> running_;
    bool Enter(const QByteArray& Session, std::stop_token Stop)
    {
        std::unique_lock Lock(mutex_);
        if (!free_.wait_for(Lock, Stop, std::chrono::seconds(5), [&] { return running_.value(Session) < 2; })) return false;
        ++running_[Session];
        return true;
    }
    void Leave(const QByteArray& Session)
    {
        {
            std::lock_guard Lock(mutex_);
            if (!--running_[Session]) running_.remove(Session);
        }
        free_.notify_all();
    }
};
}

void EnableFind(Options& Config, ViewAuthority Find)
{
    Config.features_ << "fs.find";
    Config.execute_ = [Limit = std::make_shared<Gate>(), Find = std::move(Find), Previous = Config.execute_](
        const Principal& Who, const QString& Channel, const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
        auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
        const auto Id = F.request_;
        if (!R || R->op_ != "fs.find") return Previous ? Previous(Who, Channel, F, Stop, Emit) : Fail(Id);
        auto Auth = Find(Who);
        if (!Auth || !Auth->Allows(Who, Right::Read) || Stop.stop_requested()) return Fail(Id);
        const auto& Args = R->args_;
        auto At = view::Locate(Args.value(1).toString(), Auth->Locations(Who), true);
        if (!At) return Fail(Id);
        const auto Kind = Args.value(2).toString();
        const bool Text = Kind == "text";
        const auto Limited = Args.value(8).toInteger(Text ? LineLimit : NameLimit);
        if ((Kind != "names" && !Text && Kind != "above") || Limited < 1)
            return Fail(Id, "file.range", ErrorCategory::InvalidRequest);
        if (!Limit->Enter(Who.session_, Stop)) return Fail(Id, "limit", ErrorCategory::BudgetExceeded);
        auto Leave = qScopeGuard([&] { Limit->Leave(Who.session_); });
        Walk W{*Auth, Who, Stop, Emit, Id, int(std::min<qint64>(Limited, Text ? LineLimit : NameLimit)),
            Text ? 600000 : Kind == "names" ? 120000 : 5000};
        W.clock_.start();
        W.beat_.start();
        return Text ? Lines(W, *At, Args) : Kind == "names" ? Names(W, *At, Args) : Above(W, *At);
    };
}
}

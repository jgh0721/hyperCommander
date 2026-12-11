#include "stdafx.h"
#include "contentShadow.hpp"

/// 기타 헤더파일
#include "contentBench/contentOracle.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QBitArray>
#include <QSet>
#include <algorithm>
#include <map>

namespace hc::index
{
    namespace
    {
        QString KeyText(FileKey Key)
        {
            return QStringLiteral("%1%2").arg(Key.high_, 16, 16, QLatin1Char('0')).arg(Key.low_, 16, 16, QLatin1Char('0'));
        }

        std::optional<FileKey> KeyFrom(QStringView Text)
        {
            if (Text.size() != 32) return std::nullopt;
            bool High = false, Low = false;
            const FileKey Key{Text.sliced(16).toULongLong(&Low, 16), Text.first(16).toULongLong(&High, 16)};
            return High && Low ? std::optional(Key) : std::nullopt;
        }
    }

    std::unique_ptr<ContentShadow> ContentShadow::FromEnvironment(const QString& Folder)
    {
        if (qEnvironmentVariable("HC_CONTENT_SHADOW") != QLatin1String("1")) return {};
        auto Shadow = std::make_unique<ContentShadow>(QDir(Folder).filePath("content-shadow"));
        Shadow->batch_ = std::max(1, qEnvironmentVariableIntValue("HC_CONTENT_SHADOW_BATCH"));
        return Shadow;
    }

    ContentShadow::ContentShadow(QString Folder) : folder_(std::move(Folder))
    {
        // 본문은 콘텐츠마다 파일을 만들지 않고 한 파일에 덧붙인다(D: 규모는 콘텐츠 100만 개 이상이다).
        QDir().mkpath(folder_);
        log_.setFileName(QDir(folder_).filePath("files.log"));
        log_.open(QIODevice::WriteOnly | QIODevice::Append);
        bodies_.setFileName(QDir(folder_).filePath("bodies.bin"));
        bodies_.open(QIODevice::WriteOnly | QIODevice::Append);
    }

    QString ContentShadow::contentName(const content::ContentKey& Content) const
    {
        const QByteArray Hash(reinterpret_cast<const char*>(Content.sha256_.data()), qsizetype(Content.sha256_.size()));
        return QString::fromLatin1(Hash.toHex()) + '-' + QString::number(Content.extractor_, 16) + '-' + QString::number(Content.version_);
    }

    void ContentShadow::append(FileKey Key, const QString& Content)
    {
        log_.write((KeyText(Key) + ' ' + Content + '\n').toLatin1());
    }

    void ContentShadow::Upsert(FileKey Key, const content::ContentKey& Content, const std::optional<QString>& Body, content::DocStatus Status)
    {
        std::lock_guard Lock(mutex_);
        // 본문은 엔진에 처음 들어가는 콘텐츠에만 온다(같은 내용이면 ContentIndex가 본문 없이 참조만 넘긴다). 그래서 그대로 덧붙이면
        // 콘텐츠마다 한 번씩 적힌다. 실패·제외처럼 본문이 없는 콘텐츠는 이름만 가리키고, 비교 때 본문이 없으니 맞지 않는다.
        if (Status.state_ == content::DocState::Excluded) { append(Key, QStringLiteral("-")); return; }
        const auto Name = contentName(Content);
        if (Body && Status.Searchable()) {
            const auto Bytes = Body->toUtf8();
            bodies_.write(Name.toLatin1() + '\t' + QByteArray::number(Bytes.size()) + '\n' + Bytes + '\n');
        }
        append(Key, Name);
    }

    void ContentShadow::Remove(FileKey Key)
    {
        std::lock_guard Lock(mutex_);
        append(Key, QStringLiteral("-"));
    }

    void ContentShadow::Reset()
    {
        std::lock_guard Lock(mutex_);
        log_.close();
        bodies_.close();
        files_.clear();
        ordinals_.clear();
        logRead_ = 0;
        QFile::remove(log_.fileName());
        QFile::remove(bodies_.fileName());
        log_.open(QIODevice::WriteOnly | QIODevice::Append);
        bodies_.open(QIODevice::WriteOnly | QIODevice::Append);
    }

    void ContentShadow::Flush()
    {
        std::lock_guard Lock(mutex_);
        log_.flush();
        bodies_.flush();
    }

    void ContentShadow::readLog()
    {
        // 파일 키 → 콘텐츠 번호(마지막 기록이 이긴다). 콘텐츠 이름은 번호로 한 번만 들고 있는다(D: 규모 240만 파일·100만 콘텐츠).
        QFile Log(log_.fileName());
        if (!Log.open(QIODevice::ReadOnly) || !Log.seek(logRead_)) return;
        while (!Log.atEnd()) {
            const auto Line = Log.readLine().trimmed();
            const auto Space = Line.indexOf(' ');
            const auto Key = Space > 0 ? KeyFrom(QString::fromLatin1(Line.first(Space))) : std::nullopt;
            if (!Key) continue;
            stale_.remove(*Key);
            const auto Content = Line.mid(Space + 1);
            if (Content == "-") { files_.remove(*Key); continue; }
            auto Found = ordinals_.constFind(Content);
            if (Found == ordinals_.cend()) Found = ordinals_.insert(Content, uint32_t(ordinals_.size()));
            files_.insert(*Key, *Found);
        }
        logRead_ = Log.pos();
    }

    std::vector<uint32_t> ContentShadow::references() const
    {
        std::vector<uint32_t> References(size_t(ordinals_.size()));
        for (const auto Ordinal : files_) ++References[Ordinal];
        return References;
    }

    void ContentShadow::validate(const CurrentContent& Current)
    {
        // 그림자가 꺼진 실행(같은 데이터 폴더)에서 색인에 들어간 변경은 그림자 본문에 없다. 색인이 지금 가진 콘텐츠와
        // 그림자 기록이 다른 파일은 정답도 결과도 맞춰 볼 수 없으므로 비교에서 빼고 따로 센다.
        std::vector<const QByteArray*> Names(size_t(ordinals_.size()), nullptr);
        for (auto It = ordinals_.cbegin(); It != ordinals_.cend(); ++It) Names[It.value()] = &It.key();
        for (auto It = files_.begin(); It != files_.end();) {
            const auto Content = Current(It.key());
            if (Content && Names[It.value()] && contentName(*Content).toLatin1() == *Names[It.value()]) { ++It; continue; }
            stale_.insert(It.key());
            It = files_.erase(It);
        }
        validated_ = logRead_;
    }

    std::optional<quint64> ContentShadow::Compare(QStringView Query, content::ContentBoundary Boundary, const std::vector<FileKey>& Actual,
        const CurrentContent& Current)
    {
        std::lock_guard Lock(mutex_);
        log_.flush();
        bodies_.flush();
        readLog();
        if (Current && validated_ != logRead_) validate(Current);
        // 색인이 낸 파일을 콘텐츠 번호별로 접어 둔다: 참조를 모두 낸 콘텐츠, 일부만 낸 콘텐츠(개수), 콘텐츠를 모르는 파일 수.
        const auto References = references();
        Pending Item{Query.toString(), Boundary, QBitArray(qsizetype(References.size())), {}, 0, 0};
        std::vector<uint32_t> Counts(References.size());
        QSet<FileKey> Seen;
        for (const auto Key : Actual) {
            if (Seen.contains(Key)) continue;
            Seen.insert(Key);
            ++Item.unique_;
            const auto File = files_.constFind(Key);
            if (File == files_.cend()) {
                // 색인은 알지만 그림자 기록이 없거나 다른 파일(그림자가 꺼진 동안 들어옴)은 초과로 세지 않고 따로 센다.
                if (stale_.contains(Key) || (Current && Current(Key))) { stale_.insert(Key); ++Item.stale_; }
                else ++Item.unknown_;
                continue;
            }
            ++Counts[*File];
        }
        for (size_t C = 0; C < Counts.size(); ++C) {
            if (!Counts[C]) continue;
            if (Counts[C] == References[C]) Item.full_.setBit(qsizetype(C));
            else Item.partial_.insert(uint32_t(C), Counts[C]);
        }
        pending_.push_back(std::move(Item));
        // 묶음 모드(HC_CONTENT_SHADOW_BATCH=N): 질의 N개를 모았다가 본문을 한 번만 훑어 함께 비교한다(D: 규모용).
        if (qsizetype(pending_.size()) < batch_) return 0;
        return run();
    }

    std::optional<quint64> ContentShadow::run()
    {
        auto Pending = std::move(pending_);
        pending_.clear();
        const auto References = references();
        // 정답: 그림자 본문 전수 확인(정답 하네스와 같은 판정, 낱말 경계 포함). 질의마다 맞는 콘텐츠 번호를 비트로 둔다.
        std::vector<QBitArray> Expected(Pending.size(), QBitArray(qsizetype(References.size())));
        std::map<int, std::pair<QStringList, std::vector<size_t>>> Groups;
        for (size_t I = 0; I < Pending.size(); ++I) {
            auto& Group = Groups[int(Pending[I].boundary_)];
            Group.first.append(Pending[I].query_);
            Group.second.push_back(I);
        }
        QStringList Batch;
        std::vector<uint32_t> Names;
        const auto Drain = [&] {
            if (Batch.isEmpty()) return;
            for (const auto& [Boundary, Group] : Groups) {
                const auto Answer = content::bench::Oracle(Group.first, Batch, content::ContentBoundary(Boundary));
                for (size_t Q = 0; Q < Answer.size(); ++Q)
                    for (const auto Id : Answer[Q]) Expected[Group.second[Q]].setBit(Names[Id - 1]);
            }
            Batch.clear();
            Names.clear();
        };
        // 본문을 기록해 둔 콘텐츠. 그림자가 꺼진 실행에서 처음 들어온 콘텐츠는 이 실행에서 참조만 오고 본문은 없다.
        QBitArray Read(qsizetype(References.size()));
        {
            QFile Bodies(bodies_.fileName());
            if (!Bodies.open(QIODevice::ReadOnly)) return std::nullopt;
            while (!Bodies.atEnd()) {
                const auto Head = Bodies.readLine().trimmed();
                const auto Tab = Head.indexOf('\t');
                bool Ok = false;
                const auto Size = Tab > 0 ? Head.mid(Tab + 1).toLongLong(&Ok) : -1;
                if (!Ok || Size < 0) return std::nullopt;
                const auto Bytes = Bodies.read(Size);
                Bodies.read(1);
                if (Bytes.size() != Size) return std::nullopt;
                const auto Found = ordinals_.constFind(Head.left(Tab));
                if (Found == ordinals_.cend() || *Found >= References.size() || !References[*Found] || Read.testBit(*Found)) continue;
                Read.setBit(*Found);
                Batch.append(QString::fromUtf8(Bytes));
                Names.push_back(*Found);
                if (Batch.size() >= 512) Drain();
            }
        }
        Drain();
        quint64 Total = 0;
        QFile Report(QDir(folder_).filePath("compare.log"));
        Report.open(QIODevice::WriteOnly | QIODevice::Append);
        for (size_t I = 0; I < Pending.size(); ++I) {
            const auto& Item = Pending[I];
            // 맞는 콘텐츠의 참조 가운데 색인이 내지 않은 것은 누락, 맞지 않는 콘텐츠(또는 모르는 콘텐츠)를 가리키는 파일은 초과다.
            quint64 Missing = 0, Extra = Item.unknown_, ExpectedFiles = 0, Unjudged = 0;
            const auto Hits = [&](qsizetype C) -> quint64 {
                if (C < Item.full_.size() && Item.full_.testBit(C)) return References[size_t(C)];
                return Item.partial_.value(uint32_t(C));
            };
            for (qsizetype C = 0; C < qsizetype(References.size()); ++C) {
                const bool Match = Expected[I].testBit(C);
                const auto Got = Hits(C);
                // 본문이 없는 콘텐츠는 정답을 낼 수 없으므로 초과로 세지 않고 따로 센다(처음부터 그림자를 켠 실행에서는 0).
                if (!Read.testBit(C)) { Unjudged += Got; continue; }
                if (Match) { ExpectedFiles += References[size_t(C)]; Missing += References[size_t(C)] - std::min<quint64>(Got, References[size_t(C)]); }
                else Extra += Got;
            }
            ++queries_;
            mismatches_ += Missing + Extra;
            unjudged_ += Unjudged;
            Total += Missing + Extra;
            // 로그는 로컬 전용이다(질의와 개수만, 경로·본문은 적지 않는다).
            Report.write(QStringLiteral("%1\t%2\texpected=%3\tactual=%4\tmissing=%5\textra=%6\tstale=%7\n")
                .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate), (Item.boundary_ == content::ContentBoundary::WordStart ? "startwith:"
                    : Item.boundary_ == content::ContentBoundary::WordEnd ? "endwith:" : "") + Item.query_)
                .arg(ExpectedFiles).arg(Item.unique_).arg(Missing).arg(Extra).arg(Item.stale_ + Unjudged).toUtf8());
        }
        return Total;
    }
}

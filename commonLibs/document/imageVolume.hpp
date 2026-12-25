#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QCollator>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <tuple>

namespace hc::document
{
struct Volume
{
    QString series_, unit_, edition_;
    // A whole issue sorts before its numbered parts.
    std::tuple<qlonglong, QString, qlonglong> position_{-1, {}, -1};
    bool unmarked_ = false;
};
inline Volume ParseVolume(QString Name, bool RequireMarker = false)
{
    Name = Name.normalized(QString::NormalizationForm_KC).toCaseFolded().simplified();
    if (Name.startsWith('[') && Name.endsWith(']'))
        Name = Name.mid(1, Name.size() - 2).trimmed();
    if (Name.endsWith(QStringLiteral(" 완결")))
        Name.chop(3);
    else if (Name.endsWith(QStringLiteral("(완결)")))
        Name = Name.chopped(4).trimmed();
    static const QRegularExpression Paired(R"(^(?:(.+)\s+)?(전권|후권)$)");
    const auto Pair = Paired.match(Name);
    if (Pair.hasMatch())
        return {Pair.captured(1), QStringLiteral("전후권"), {}, {Pair.captured(2) == QStringLiteral("전권") ? 1 : 2, {}, -1}};
    static const QRegularExpression Explicit(
        R"((?:vol\.?|v)\s*(\d+(?:\.\d+|\s*-\s*\d+)?)|(\d+(?:\.\d+|\s*-\s*\d+)?)\s*(권|화|회))");
    static const QRegularExpression Bare(R"(^(?:(.*?\S)\s+)?(\d+(?:\.\d+|\s*-\s*\d+)?)$)");
    // The series title itself may contain an earlier volume marker.
    auto Matches = Explicit.globalMatch(Name);
    QRegularExpressionMatch Match;
    while (Matches.hasNext())
        Match = Matches.next();
    QString Series, Number, Unit, Edition;
    const bool Unmarked = !Match.hasMatch();
    if (Unmarked)
    {
        if (RequireMarker) return {};
        Match = Bare.match(Name);
        if (!Match.hasMatch())
            return {};
        Series = Match.captured(1);
        Number = Match.captured(2);
        Unit = QStringLiteral("화");
    }
    else
    {
        Series = Name.left(Match.capturedStart()).trimmed();
        Edition = Name.mid(Match.capturedEnd());
        if (Edition.startsWith('.'))
        {
            // A dot before a bracketed edition label (v01.(eBook)) separates the fields.
            Edition = Edition.mid(1).trimmed();
            if (!Edition.startsWith('(') && !Edition.startsWith('['))
                return {};
        }
        else if (Edition.startsWith(','))
            return {};
        Edition = Edition.trimmed();
        Number = Match.captured(1).isEmpty() ? Match.captured(2) : Match.captured(1);
        Unit = Match.captured(3);
        if (Unit.isEmpty())
            Unit = QStringLiteral("권");
        if (Unit == QStringLiteral("회"))
            Unit = QStringLiteral("화");
    }
    bool Ok = false;
    const auto Major = Number.section('-', 0, 0).section('.', 0, 0).toLongLong(&Ok);
    if (!Ok)
        return {};
    const auto Part = Number.contains('-') ? Number.section('-', 1).toLongLong(&Ok) : -1;
    if (!Ok)
        return {};
    auto Fraction = Number.section('.', 1);
    while (Fraction.endsWith('0')) Fraction.chop(1);
    return {Series, Unit, Edition, {Major, Fraction, Part}, Unmarked};
}

// A filename can have the number attached to the title (코믹01, Aa.01).
// Keep the stricter chapter-directory parser unchanged.
inline Volume ParseBookName(const QString& Name)
{
    auto Parsed = ParseVolume(Name);
    if (std::get<0>(Parsed.position_) >= 0) {
        // Scan metadata can vary by volume. Keep actual edition labels such as (eBook).
        static const QRegularExpression Metadata(R"((?:\s*\[(?:원본|\d+\s*px)\])+$)");
        Parsed.edition_.remove(Metadata);
        return Parsed;
    }
    static const QRegularExpression Attached(R"(^(.+?[^\d\s])(\d+(?:\.\d+|-\d+)?)$)");
    const auto Match = Attached.match(Name);
    if (!Match.hasMatch()) return {};
    auto Result = ParseVolume(Match.captured(2));
    Result.series_ = Match.captured(1).normalized(QString::NormalizationForm_KC).toCaseFolded().simplified();
    return Result;
}

// Reading order of the images in a book: files before folders, chapter folders by number.
class PageOrder
{
public:
    PageOrder()
    {
        sort_.setNumericMode(true);
        sort_.setCaseSensitivity(Qt::CaseInsensitive);
    }
    // Every name has to be added before it is compared.
    void Add(const QString& Name)
    {
        const auto Parts = Name.split('/');
        for (qsizetype I = 0; I + 1 < Parts.size(); ++I) {
            if (folders_.contains(Parts[I])) continue;
            auto Key = ParseVolume(Parts[I]);
            if (std::get<0>(Key.position_) < 0) {
                Key.series_ = Parts[I];
                if (Key.series_.startsWith('[') && Key.series_.endsWith(']'))
                    Key.series_ = Key.series_.mid(1, Key.series_.size() - 2);
            }
            folders_.insert(Parts[I], std::move(Key));
        }
    }
    int Compare(const QString& A, const QString& B) const
    {
        const auto Left = A.split('/'), Right = B.split('/');
        for (int I = 0; I < qMin(Left.size(), Right.size()); ++I)
        {
            const bool LeftFolder = I + 1 < Left.size(), RightFolder = I + 1 < Right.size();
            if (LeftFolder != RightFolder) return LeftFolder ? 1 : -1;
            if (Left[I] == Right[I]) continue;
            if (LeftFolder) {
                const auto& L = *folders_.constFind(Left[I]);
                const auto& R = *folders_.constFind(Right[I]);
                if (const auto C = sort_.compare(L.series_, R.series_)) return C;
                if (L.position_ != R.position_) return L.position_ < R.position_ ? -1 : 1;
            }
            if (const auto C = sort_.compare(Left[I], Right[I])) return C;
            if (LeftFolder) return Left[I] < Right[I] ? -1 : 1;
        }
        if (Left.size() != Right.size()) return Left.size() < Right.size() ? -1 : 1;
        return A == B ? 0 : A < B ? -1 : 1;
    }
    bool HasFolders() const { return !folders_.isEmpty(); }
    // Orders the files of one folder as Compare does, for sorting many of them.
    QCollatorSortKey FileKey(const QString& Name) const { return sort_.sortKey(Name); }
private:
    QCollator sort_;
    QHash<QString, Volume> folders_;
};

class AdjacentVolumes
{
public:
    AdjacentVolumes(const QString& Name, int Direction)
        : current_(ParseBookName(Name)), direction_(Direction), best_(current_.position_) {}
    bool Valid() const { return std::get<0>(current_.position_) >= 0 && (direction_ == 1 || direction_ == -1); }
    void Consider(const QString& Name, const QString& Path)
    {
        const auto Candidate = ParseBookName(Name);
        // Bare numbers default to chapters inside archives, but can also name books in a volume series.
        const bool Compatible = Candidate.unit_ == current_.unit_ ||
            (current_.unmarked_ && Candidate.unit_ == QStringLiteral("권")) ||
            (Candidate.unmarked_ && current_.unit_ == QStringLiteral("권"));
        if (!Compatible || Candidate.series_ != current_.series_ || Candidate.edition_ != current_.edition_)
            return;
        const auto& Position = Candidate.position_;
        if (std::get<0>(Position) < 0 || qAbs(std::get<0>(Position) - std::get<0>(current_.position_)) > 1 ||
            (direction_ > 0 ? Position <= current_.position_ : Position >= current_.position_))
            return;
        if (paths_.isEmpty() || (direction_ > 0 ? Position < best_ : Position > best_)) {
            best_ = Position;
            paths_.clear();
        }
        if (Position == best_) paths_ << Path;
    }
    QStringList Paths() const { auto Result = paths_; Result.sort(); return Result; }
private:
    Volume current_;
    int direction_;
    decltype(Volume::position_) best_;
    QStringList paths_;
};
} // namespace hc::document

#pragma once

#include "commonLibs/remote/path/location.hpp"
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <functional>

namespace hc::remote::panel
{
    struct Pc
    {
        QString id_, name_;
        bool visible_ = true;
    };
    // 등록한 PC 목록. 등록 파일은 앱이 읽는다(pcNames.cpp). 화면을 그릴 때마다 부르므로 바로 돌아와야 한다.
    // Fresh면 방금 등록한 PC도 빠지지 않게 등록 파일을 다시 확인한다.
    inline std::function<QList<Pc>(bool Fresh)> pcSource;

    // 다른 PC가 허용한 맨 위 위치(PC id별 hc:// 주소). 드라이브 일부만 허용한 PC에서 그 위 폴더로 올라가지 않게 한다.
    // 목록을 읽은 화면이 채운다. UI 스레드에서만 쓴다.
    inline QMap<QString, QStringList> pcRoots;

    inline bool IsPeer(QStringView Text) { return Text.startsWith(u"hc:", Qt::CaseInsensitive); }
    inline bool IsPeer(const Location &L) { return L.root_.starts_with("hc:"); }
    inline QString PcName(const QString &Id)
    {
        for (const bool Fresh : {false, true})
            for (const auto &One : pcSource ? pcSource(Fresh) : QList<Pc>())
                if (One.id_ == Id)
                    return One.name_;
        return {};
    }
    // 지운 PC는 뜻을 알 수 없는 번호 대신 이유를 보인다.
    inline QString PcLabel(const QString &Id)
    {
        const auto Name = PcName(Id);
        return Name.isEmpty() ? QObject::tr("등록되지 않은 PC") : Name;
    }
    inline bool IsRemote(QStringView Text)
    {
        return Text.startsWith(u"sftp:", Qt::CaseInsensitive) || Text.startsWith(u"hc:", Qt::CaseInsensitive);
    }
    inline bool IsRemote(const Location &L)
    {
        return IsRemote(QString::fromLatin1(L.root_.data(), qsizetype(qMin<size_t>(5, L.root_.size()))));
    }

    // WCX exposes "/" as the mounted directory. The wire codec accepts only
    // non-empty relative members, so encode an empty final hop at this boundary.
    inline std::optional<Location> ParsePath(QString Path, QByteArray Charset = "UTF-8")
    {
        const bool Mounted = Path.endsWith("!/");
        if (Mounted)
            Path.chop(2);
        auto L = Parse(Path, Charset);
        if (!L || !Mounted)
            return L;
        if (L->nesting_.size() >= 8 || Path.endsWith('/') || Path.size() + 2 > 32768)
            return {};
        L->kind_ = storage::LocatorKind::Archive;
        L->nesting_.push_back({"wcx", "/"});
        return L;
    }
    inline QString Path(Location L)
    {
        if (!IsRemote(L))
            return {};
        if (L.kind_ != storage::LocatorKind::Archive || L.nesting_.empty() || L.nesting_.back().entry_ != "/")
            return Uri(L);
        if (L.nesting_.size() > 8 || L.nesting_.back().provider_ != "wcx")
            return {};
        L.nesting_.pop_back();
        if (L.nesting_.empty())
            L.kind_ = storage::LocatorKind::Plugin;
        auto Outer = Uri(L);
        if (Outer.isEmpty() || Outer.endsWith('/') || Outer.size() + 2 > 32768)
            return {};
        return Outer + "!/";
    }
    inline std::optional<Location> Up(const Location &L)
    {
        auto Text = Path(L);
        if (Text.isEmpty())
            return {};
        if (Text.endsWith("!/"))
        {
            Text.chop(2);
            auto Outer = Parse(Text);
            return Outer ? Up(*Outer) : std::nullopt;
        }
        if (!L.nesting_.empty() && L.nesting_.back().entry_.find('/') == std::string::npos)
            return ParsePath(Text.left(Text.lastIndexOf('/') + 1));
        return Parent(L);
    }
    inline QString Id(const Location &L)
    {
        return QString::fromStdString(L.root_).section('/', 2, 2);
    }
    inline QJsonObject Profile(const QJsonObject &Section, const QString &Id)
    {
        for (auto V : Section["items"].toArray())
        {
            auto I = V.toObject();
            if (I["type"] == "sftp" && I["id"] == Id)
                return I;
        }
        return {};
    }
    inline QByteArray Charset(const QJsonObject &Profile)
    {
        return Profile["advanced"].toObject()["charset"].toString("UTF-8").toLatin1();
    }
    inline std::optional<Location> Descend(Location At, const QString &Text, const QByteArray &Codec)
    {
        for (const auto &Part : Text.split('/', Qt::SkipEmptyParts))
        {
            if (Part == ".")
                continue;
            const auto Raw = Part == ".." ? std::nullopt : NameBytes(Part, Codec);
            const auto Next = Part == ".." ? Up(At) : Raw ? Child(At, *Raw) : std::nullopt;
            if (!Next)
                return {};
            At = *Next;
        }
        return At;
    }
    inline QString Label(Location L, const QJsonObject &Section, bool Edit = false)
    {
        const bool Peer = IsPeer(L);
        auto I = Profile(Section, Id(L));
        if (I.isEmpty() && !Peer)
            return Path(L);
        const auto Name = Peer ? PcLabel(Id(L)) : I["name"].toString();
        const auto Text = Path(L);
        if (Text.endsWith("!/"))
        {
            auto Outer = Parse(Text.chopped(2));
            return Outer ? Display(*Outer, Name, Charset(I), Edit) + (Peer && Edit ? "!\\" : "!/") : QString{};
        }
        auto Shown = Display(L, Name, Charset(I), Edit);
        if (Peer && Edit)
        {
            Shown = Shown.trimmed();
            if (Shown.endsWith(':') && Shown.size() > Name.size())
                Shown += '\\';
        }
        return Shown;
    }
    // Place가 Folder이거나 그 안에 있다. 이름의 대소문자는 서버(SFTP)에서만 구분한다.
    inline bool Holds(const QString &Folder, const QString &Place)
    {
        const auto Case = Folder.startsWith("sftp://") ? Qt::CaseSensitive : Qt::CaseInsensitive;
        return Place.compare(Folder, Case) == 0 || Place.startsWith(Folder + '/', Case);
    }
    // PC 이름을 뺀 그 PC 안의 경로. 실행 위치를 따로 보이는 곳에서 쓴다.
    inline QString PcFolder(const Location &L)
    {
        return Label(L, {}, true).mid(PcLabel(Id(L)).size()).trimmed();
    }
    // 창 제목 · 방문 기록 · 작업 이력처럼 전체 위치를 글자 하나로 보일 때 쓴다.
    inline QString Readable(const QString &Text)
    {
        if (!IsPeer(Text))
            return Text;
        const auto L = ParsePath(Text);
        return L ? Label(*L, {}, true) : Text;
    }
    inline QString LastSegment(const Location &L, const QJsonObject &Section)
    {
        if (IsPeer(L))
        {
            auto Text = PcFolder(L);
            while (Text.endsWith('\\'))
                Text.chop(1);
            if (pcRoots.value(Id(L)).contains(Path(L)))
                return Text;
            return Text.isEmpty() ? PcLabel(Id(L)) : Text.section('\\', -1);
        }
        auto I = Profile(Section, Id(L));
        if (I.isEmpty())
            return Path(L);
        const auto Name = I["name"].toString();
        auto Text = Label(L, Section, true);
        if (Text == Name + ":/")
            return Name;
        if (Text.endsWith("!/"))
            Text.chop(1);
        return Text.section('/', -1);
    }
    inline std::optional<Location> UpVisible(const Location &L)
    {
        return IsPeer(L) && pcRoots.value(Id(L)).contains(Path(L)) ? ParsePath("hc://" + Id(L) + '/') : Up(L);
    }
    // 탭 이름. 다른 PC의 탭은 이름이 같은 내 PC 폴더와 구별되게 PC 이름을 붙인다.
    inline QString TabText(const Location &L, const QJsonObject &Section)
    {
        const auto Last = LastSegment(L, Section);
        const auto Name = IsPeer(L) ? PcLabel(Id(L)) : QString();
        return Name.isEmpty() || Last == Name ? Last : Last + QStringLiteral(" · ") + Name;
    }
    // 명령 줄에서 친 'cd' 대상. '/'나 드라이브로 시작하면 그 연결의 맨 위부터, 아니면 At에서 한 단계씩 옮긴다.
    inline std::optional<Location> Within(Location At, QString Text, const QJsonObject &Section)
    {
        const auto Whole = Path(At);
        const bool Peer = Whole.startsWith("hc://");
        const auto Codec = Charset(Profile(Section, Id(At)));
        const auto Server = Whole.section('/', 0, 2) + '/';
        if (Peer)
        {
            Text.replace('\\', '/');
            const bool Drive = Text.size() > 1 && Text[1] == ':' && Text[0].isLetter() && Text[0].unicode() < 128;
            const auto Root = Drive ? Text.left(2).toUpper() : Whole.section('/', 3, 3);
            if (Drive)
                Text = Text.mid(2);
            else if (!Text.startsWith('/'))
                return Text.isEmpty() ? std::nullopt : Descend(At, Text, Codec);
            const auto Top = ParsePath(Server + Root, Codec);
            return Top ? Descend(*Top, Text, Codec) : std::nullopt;
        }
        if (!Text.startsWith('/'))
            return Descend(At, Text, Codec);
        const auto Top = ParsePath(Server, Codec);
        return Top ? Descend(*Top, Text, Codec) : std::nullopt;
    }
    // 화면에 보이는 '작업실 PC D:\폴더'를 위치로 바꾼다. 이름이 같은 PC가 여럿이면 지금 보는 PC(Current)를 고른다.
    // 폴더 이름의 % 와 # 은 글자 그대로다. 압축 파일 안은 보이는 대로 '파일.zip!\안쪽'으로 적는다.
    inline std::optional<Location> PcPath(const QString &Input, const QString &Current = {})
    {
        std::optional<Pc> Found;
        QString Rest;
        for (const auto &One : pcSource ? pcSource(true) : QList<Pc>())
        {
            if (One.name_.isEmpty() || !Input.startsWith(One.name_, Qt::CaseInsensitive))
                continue;
            const auto Tail = Input.mid(One.name_.size());
            const auto Inside = Tail.trimmed();
            const bool Drive = Inside.size() > 1 && Inside[1] == ':' && Inside[0].isLetter() && Inside[0].unicode() < 128
                && (Inside.size() == 2 || Inside[2] == '\\' || Inside[2] == '/');
            if (!(Drive && Tail[0].isSpace()) && !(Inside.isEmpty() && One.id_ == Current))
                continue;
            if (Found && (Found->name_.size() > One.name_.size() || (Found->name_.size() == One.name_.size() && Found->id_ == Current)))
                continue;
            Found = One;
            Rest = Inside;
        }
        if (!Found)
            return {};
        auto At = ParsePath("hc://" + Found->id_ + '/');
        Rest.replace('\\', '/');
        const auto Hops = Rest.split("!/");
        for (qsizetype I = 0; At && I < Hops.size(); ++I)
        {
            if (!I)
            {
                if (!Hops[0].isEmpty())
                    At = Within(*At, Hops[0], {});
                continue;
            }
            QStringList Parts;
            for (const auto &Part : Hops[I].split('/', Qt::SkipEmptyParts))
                Parts << QString::fromLatin1(Part.toUtf8().toPercentEncoding());
            At = ParsePath(Path(*At) + "!/" + Parts.join('/'));
        }
        return At;
    }
    inline QMap<QString, QString> Aliases(const QString &Input, const QJsonObject &Section)
    {
        const int Colon = Input.indexOf(":/");
        if (Colon <= 1 || Input.contains("://") || IsRemote(Input))
            return {};
        for (auto Scheme : {"wfx:", "dopus:", "shell:"})
            if (Input.startsWith(Scheme, Qt::CaseInsensitive))
                return {};
        QMap<QString, QString> Matches;
        for (auto V : Section["items"].toArray())
        {
            const auto I = V.toObject();
            if (I["type"] == "sftp" && I["name"] == Input.left(Colon))
                Matches.insert(I["id"].toString(), I["user"].toString() + "@" + I["host"].toString());
        }
        return Matches;
    }
    inline QString StoredPath(const Location &L)
    {
        return IsRemote(L) ? Path(L) : QString::fromStdString(L.root_);
    }
    inline QString HistoryText(const Location &L)
    {
        return IsRemote(L) ? Readable(Path(L)) : QDir::toNativeSeparators(QString::fromStdString(L.root_));
    }
} // namespace hc::remote::panel

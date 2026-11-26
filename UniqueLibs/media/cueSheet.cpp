#include "stdafx.h"
#include "cueSheet.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QStringConverter>

namespace hc::media
{
bool ReadCue(const QString &Path, std::vector<CueTrack> &Tracks, QString &Error)
{
    QFile File(Path);
    if (!File.open(QIODevice::ReadOnly))
    {
        Error = File.errorString();
        return false;
    }
    if (File.size() > 16 * 1024 * 1024)
    {
        Error = QObject::tr("큐시트가 너무 큽니다.");
        return false;
    }
    const auto Data = File.readAll();
    const auto Encoding = QStringConverter::encodingForData(Data).value_or(QStringConverter::Utf8);
    QStringDecoder Decoder(Encoding);
    QString Text = Decoder.decode(Data);
    if (Decoder.hasError())
        Text = QString::fromLocal8Bit(Data);
    struct Entry
    {
        CueTrack track_;
        bool audio_ = false;
        int group_ = 0, line_ = 0;
    };
    std::vector<Entry> Entries;
    QString Source, Album, AlbumArtist, Date, Genre;
    int Group = 0, Line = 0;
    auto Fail = [&](const QString &Why) {
        Error = QObject::tr("CUE %1행 · %2").arg(Line).arg(Why);
        return false;
    };
    const QRegularExpression Tokens(QStringLiteral(R"cue("([^"]*)"|(\S+))cue"));
    for (const auto &Raw : Text.split('\n'))
    {
        ++Line;
        QStringList Args;
        for (auto It = Tokens.globalMatch(Raw.trimmed()); It.hasNext();)
        {
            const auto M = It.next();
            Args << (!M.captured(1).isNull() ? M.captured(1) : M.captured(2));
        }
        if (Args.isEmpty())
            continue;
        const auto Cmd = Args.takeFirst().toUpper();
        const QString Value = Args.join(' ');
        if (Cmd == "FILE")
        {
            if (Args.size() < 2)
                return Fail(QObject::tr("FILE 경로가 없습니다."));
            Args.removeLast();
            Source = QDir::cleanPath(QFileInfo(Path).dir().absoluteFilePath(Args.join(' ')));
            ++Group;
        }
        else if (Cmd == "TRACK")
        {
            bool Ok = false;
            int Num = Args.value(0).toInt(&Ok);
            if (Source.isEmpty() || !Ok || Num <= 0 || Args.size() != 2)
                return Fail(QObject::tr("TRACK 번호 또는 FILE이 올바르지 않습니다."));
            Entry E;
            E.group_ = Group;
            E.line_ = Line;
            E.audio_ = Args[1].compare("AUDIO", Qt::CaseInsensitive) == 0;
            E.track_.source_ = Source;
            E.track_.number_ = QString("%1").arg(Num, 2, 10, QChar('0'));
            E.track_.beginCd_ = -1;
            Entries.push_back(std::move(E));
        }
        else if (Cmd == "INDEX" && Args.value(0) == "01")
        {
            const auto Parts = Args.value(1).split(':');
            bool A = false, B = false, C = false;
            const int Min = Parts.value(0).toInt(&A), Sec = Parts.value(1).toInt(&B), Frame = Parts.value(2).toInt(&C);
            if (Entries.empty() || Entries.back().group_ != Group || Entries.back().track_.beginCd_ >= 0 || Parts.size() != 3 ||
                !A || !B || !C || Min < 0 || Sec < 0 || Sec > 59 || Frame < 0 || Frame > 74)
                return Fail(QObject::tr("INDEX 01 위치가 올바르지 않습니다."));
            Entries.back().track_.beginCd_ = (qint64(Min) * 60 + Sec) * 75 + Frame;
        }
        else if (Cmd == "TITLE" || Cmd == "PERFORMER")
        {
            if (Entries.empty())
            {
                (Cmd == "TITLE" ? Album : AlbumArtist) = Value;
            }
            else
            {
                (Cmd == "TITLE" ? Entries.back().track_.title_ : Entries.back().track_.artist_) = Value;
            }
        }
        else if (Cmd == "REM" && Args.size() > 1)
        {
            const auto Key = Args.takeFirst().toUpper();
            if (Key == "DATE")
                Date = Args.join(' ');
            if (Key == "GENRE")
                Genre = Args.join(' ');
        }
    }
    std::vector<CueTrack> Parsed;
    for (size_t I = 0; I < Entries.size(); ++I)
    {
        auto &E = Entries[I];
        auto &T = E.track_;
        Line = E.line_;
        if (T.beginCd_ < 0)
            return Fail(QObject::tr("INDEX 01이 없습니다."));
        if (I + 1 < Entries.size() && Entries[I + 1].group_ == E.group_)
        {
            T.endCd_ = Entries[I + 1].track_.beginCd_;
            if (T.endCd_ <= T.beginCd_)
                return Fail(QObject::tr("트랙 경계가 역순이거나 중복됩니다."));
        }
        if (!E.audio_)
            continue;
        if (T.title_.isEmpty())
            T.title_ = QStringLiteral("Track ") + T.number_;
        if (T.artist_.isEmpty())
            T.artist_ = AlbumArtist;
        T.album_ = Album;
        T.albumArtist_ = AlbumArtist;
        T.date_ = Date;
        T.genre_ = Genre;
        Parsed.push_back(T);
    }
    if (Parsed.empty())
        return Fail(QObject::tr("오디오 트랙이 없습니다."));
    Tracks = std::move(Parsed);
    return true;
}
} // namespace hc::media

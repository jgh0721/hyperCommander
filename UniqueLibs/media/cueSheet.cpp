#include "stdafx.h"
#include "cueSheet.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QStringConverter>
#include <algorithm>

namespace hc::media
{
bool ReadCue(const QString &Path, std::vector<CueTrack> &Tracks, QString &Error, CueFilePaths FilePaths)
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
    auto Encoding = QStringConverter::encodingForData(Data);
    if (!Encoding && Data.size() >= 4)
    {
        // BOM 없는 UTF-16도 첫 CUE 명령 또는 앞쪽 공백은 ASCII 코드 단위로 시작한다.
        const auto First = static_cast<unsigned char>(Data[Data[0] == '\0' ? 1 : 0]);
        if ((First >= ' ' && First <= '~') || First == '\t' || First == '\r' || First == '\n')
            Encoding = QStringConverter::encodingForData(Data, First);
    }
    QStringDecoder Decoder(Encoding.value_or(QStringConverter::Utf8), QStringConverter::Flag::Stateless);
    QString Text = Decoder.decode(Data);
    if (!Encoding && Decoder.hasError())
        // ANSI 큐시트에는 코드 페이지 표식이 없으므로 Windows의 시스템 코드 페이지를 따른다.
        Text = QString::fromLocal8Bit(Data);
    const bool Utf16 = Encoding == QStringConverter::Utf16LE || Encoding == QStringConverter::Utf16BE;
    const bool Utf32 = Encoding == QStringConverter::Utf32LE || Encoding == QStringConverter::Utf32BE;
    if ((Encoding && Decoder.hasError()) || (Utf16 && Data.size() % 2) || (Utf32 && Data.size() % 4) ||
        !Text.isValidUtf16() || Text.contains(QChar::Null))
    {
        Error = QObject::tr("큐시트의 문자 인코딩이 올바르지 않습니다.");
        return false;
    }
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
    const QDir SheetDirectory = QFileInfo(Path).absoluteDir();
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
            const auto Reference = Args.join(' ');
            if (FilePaths == CueFilePaths::WithinSheetDirectory)
            {
                // 빠른 보기에서 큐시트를 선택하는 것만으로 다른 위치의 파일을 열지 않는다.
                const auto Relative = QDir::fromNativeSeparators(Reference);
                const auto Clean = QDir::cleanPath(Relative);
                const auto Parts = Relative.split('/', Qt::SkipEmptyParts);
                if (Clean.isEmpty() || Clean == "." || Clean == ".." || Clean.startsWith("../") ||
                    QDir::isAbsolutePath(Relative) || Relative.contains(':') || Relative.contains(QChar::Null) ||
                    std::any_of(Parts.cbegin(), Parts.cend(), [](const QString &Part) {
                        return Part != "." && Part != ".." && (Part.endsWith(' ') || Part.endsWith('.'));
                    }))
                    return Fail(QObject::tr("FILE 경로는 큐시트 폴더 안의 상대 경로여야 합니다."));
            }
            Source = QDir::cleanPath(SheetDirectory.absoluteFilePath(Reference));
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

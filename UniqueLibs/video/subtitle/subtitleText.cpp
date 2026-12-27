#include "stdafx.h"
#include "subtitleText.hpp"
/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/document/documentTextCodec.hpp"
/// 공통 라이브러리
#include "commonLibs/storage/nativePath.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video::subtitle
{
    QString Language(QString Code)
    {
        Code = Code.trimmed().toLower().replace('_', '-').section('-', 0, 0);
        if (Code.endsWith("cc") && Code.size() > 3)
            Code.chop(2);
        if (Code == "kr")
            return "ko";
        if (Code == "jp")
            return "ja";
        if (Code == "cn" || Code == "tw")
            return "zh";
        if (Code == "und")
            return {};
        const auto Id = QLocale::codeToLanguage(Code);
        return Id == QLocale::AnyLanguage || Id == QLocale::C ? Code : QLocale::languageToCode(Id);
    }

    SidecarFile::SidecarFile(const QString &Path)
    {
        if (Cancelled() || !IsMediaPath(Path))
            return;
        const auto Name = storage::native::ExtendedPath(QDir::cleanPath(Path).toStdWString());
        const auto File = CreateFileW(Name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return;
        handle_ = File;
        LARGE_INTEGER N{};
        if (!Cancelled() && GetFileType(File) == FILE_TYPE_DISK && GetFileSizeEx(File, &N))
            size_ = N.QuadPart;
    }

    SidecarFile::~SidecarFile()
    {
        if (handle_)
            CloseHandle(handle_);
    }

    bool ReadOverlapped(void *File, qint64 Offset, QByteArray &Buffer, std::stop_token Stop)
    {
        if (Stop.stop_requested())
            return false;
        OVERLAPPED Op{};
        Op.Offset = DWORD(Offset);
        Op.OffsetHigh = DWORD(quint64(Offset) >> 32);
        DWORD Got = 0;
        if (!ReadFile(File, Buffer.data(), DWORD(Buffer.size()), &Got, &Op))
        {
            if (GetLastError() != ERROR_IO_PENDING)
                return false;
            // Register after submission. A stop in between invokes the callback immediately.
            // Drain cancellation before the stack OVERLAPPED, buffer or file can go away.
            std::stop_callback Cancel(Stop, [&] { CancelIoEx(File, &Op); });
            if (!GetOverlappedResult(File, &Op, &Got, TRUE))
                return false;
        }
        return !Stop.stop_requested() && Got == Buffer.size();
    }

    QByteArray SidecarFile::Chunk(qint64 Offset, int Count)
    {
        if (Cancelled() || Offset < 0 || Offset >= size_ || Count <= 0)
            return {};
        if (testing::beforeRead)
            testing::beforeRead();
        QByteArray Bytes(qMin<qint64>(Count, size_ - Offset), Qt::Uninitialized);
        if (!ReadOverlapped(handle_, Offset, Bytes, guard_.Token()))
            return {};
        return Bytes;
    }

    QByteArray Read(const QString &Path)
    {
        SidecarFile File(Path);
        if (File.Size() <= 0 || File.Size() > MaxBytes)
            return {};
        return File.Chunk(0, int(File.Size()));
    }

    namespace
    {
        QString decode(const QByteArray &Bytes, QString &Encoding)
        {
            const bool Auto = Encoding.isEmpty() || Encoding.compare("auto", Qt::CaseInsensitive) == 0;
            auto Decoded = document::DecodeDocumentText(Bytes, Auto ? QString{} : Encoding);
            if (!Decoded.HasValue() && Auto && !Bytes.startsWith("\xff\xfe") && !Bytes.startsWith("\xfe\xff") &&
                !Bytes.startsWith("\xef\xbb\xbf"))
            {
                for (const auto *Name : {"Shift_JIS", "GB18030", "System"})
                {
                    Decoded = document::DecodeDocumentText(Bytes, Name);
                    if (Decoded.HasValue())
                        break;
                }
            }
            if (!Decoded.HasValue())
                return {};
            Encoding = Decoded.Value().encoding_;
            auto &Text = Decoded.Value().text_;
            return Text.replace("\r\n", "\n").replace('\r', '\n');
        }

        QString unescape(QString Text)
        {
            return Text.replace("&nbsp;", " ", Qt::CaseInsensitive)
                .replace("&lt;", "<")
                .replace("&gt;", ">")
                .replace("&quot;", "\"")
                .replace("&apos;", "'")
                .replace("&amp;", "&");
        }

        qint64 stamp(QStringView Time)
        {
            static const QRegularExpression Pattern(R"(^(?:(\d{1,4}):)?(\d{1,2}):(\d{2})[.,:](\d{1,3})$)");
            const auto M = Pattern.matchView(Time.trimmed());
            if (!M.hasMatch() || M.capturedView(2).toInt() >= 60 || M.capturedView(3).toInt() >= 60)
                return -1;
            return ((M.capturedView(1).toLongLong() * 60 + M.capturedView(2).toInt()) * 60 +
                    M.capturedView(3).toInt()) *
                       1000 +
                   M.captured(4).leftJustified(3, '0').toInt();
        }

        void parseSmi(Script &Out, const QString &Text, const QString &Selector, bool Inspect)
        {
            static const QRegularExpression Sync(
                R"((?i)<sync\b[^>]{0,256}?\bstart\s*=\s*["']?(\d{1,11})\b[^>]{0,256}>)");
            static const QRegularExpression Para(R"((?i)<p\b([^>]{0,256})>)");
            static const QRegularExpression Class(R"((?i)\bclass\s*=\s*["']?([\w-]{1,48}))");
            static const QRegularExpression Css(R"((?i)\.([\w-]+)\s*\{[^}]{0,512}?\blang\s*:\s*([\w-]+))");
            QHash<QString, QString> Lang;
            for (auto It = Css.globalMatch(Text); It.hasNext() && Lang.size() < 256;)
            {
                auto M = It.next();
                Lang[M.captured(1).toLower()] = Language(M.captured(2));
            }
            QMap<qint64, QString> Events;
            auto It = Sync.globalMatch(Text);
            if (!It.hasNext())
                return;
            auto Current = It.next();
            int Count = 0;
            while (Current.hasMatch() && ++Count <= MaxCues)
            {
                const auto Start = Current.capturedView(1).toLongLong();
                const auto From = Current.capturedEnd();
                Current = It.hasNext() ? It.next() : QRegularExpressionMatch{};
                if (Start >= MaxTimeMs)
                    continue;
                const auto Block =
                    QStringView(Text)
                        .sliced(From, (Current.hasMatch() ? Current.capturedStart() : Text.size()) - From)
                        .left(MaxLine * 4);
                auto Ps = Para.globalMatchView(Block);
                auto P = Ps.hasNext() ? Ps.next() : QRegularExpressionMatch{};
                do
                {
                    const auto Key = Class.matchView(P.capturedView(1)).captured(1).toLower();
                    const auto Code = Lang.value(Key, Language(Key));
                    if (!Out.classes_.contains(Code) && Out.classes_.size() < 256)
                        Out.classes_.append(Code);
                    const auto Begin = P.hasMatch() ? P.capturedEnd() : 0;
                    P = Ps.hasNext() ? Ps.next() : QRegularExpressionMatch{};
                    if (Inspect ||
                        (!Code.isEmpty() && Code != (Selector.isEmpty() ? Out.classes_.first() : Language(Selector))))
                        continue;
                    auto Part = Block.sliced(Begin, (P.hasMatch() ? P.capturedStart() : Block.size()) - Begin)
                                    .left(MaxLine)
                                    .toString()
                                    .simplified();
                    auto &Line = Events[Start];
                    if (!Line.isEmpty() && Line.size() < MaxLine)
                        Line += "<br>";
                    if (Line.size() < MaxLine)
                        Line += Part;
                } while (P.hasMatch());
            }
            for (auto E = Events.cbegin(); E != Events.cend(); ++E)
            {
                Cue C = Plain(E.value());
                if (C.text_.trimmed().isEmpty())
                    continue;
                C.start_ = E.key();
                C.end_ = std::next(E) == Events.cend() ? qMin(MaxTimeMs, C.start_ + 5000) : std::next(E).key();
                Out.cues_.append(std::move(C));
            }
        }

        void vttSettings(Cue &C, const QString &Settings)
        {
            static const QRegularExpression Attr(R"((line|position|size):(\d{1,3})%)");
            for (auto It = Attr.globalMatch(Settings); It.hasNext();)
            {
                auto M = It.next();
                int Value = qMin(100, M.capturedView(2).toInt());
                if (M.capturedView(1) == u"position")
                    C.x_ = Value;
                else if (M.capturedView(1) == u"line")
                    C.y_ = Value;
                else
                    C.width_ = qMax(1, Value);
            }
            if (Settings.contains("align:start") || Settings.contains("align:left"))
                C.alignment_ = Qt::AlignLeft;
            if (Settings.contains("align:end") || Settings.contains("align:right"))
                C.alignment_ = Qt::AlignRight;
        }
    } // namespace

    Cue Plain(QString Text, bool Ass)
    {
        Cue Result;
        Text.truncate(MaxLine);
        if (Ass)
        {
            static const QRegularExpression Tags(R"(\{[^}]*\})");
            Result.text_ = Text.remove(Tags).replace("\\N", "\n").replace("\\n", "\n").replace("\\h", " ").trimmed();
            return Result;
        }
        // Keep a small whitelist. Do not let HTML resolve resources or alter the document layout.
        static const QRegularExpression Tags(R"(<(/?)([a-zA-Z][\w.-]*)([^>]{0,256})>|<\d{2}:[^>]{0,24}>)");
        static const QRegularExpression Color(R"((?i)\bcolor\s*=\s*['"]?(#[\da-f]{6}|\w+))");
        QList<std::pair<QString, QTextCharFormat>> Stack;
        QTextCharFormat Format;
        qsizetype At = 0;
        auto Append = [&](QStringView Part) {
            if (Part.isEmpty())
                return;
            int Start = int(Result.text_.size());
            Result.text_ += unescape(Part.toString());
            if (!Format.isEmpty())
                Result.formats_.append({Start, int(Result.text_.size()) - Start, Format});
        };
        for (auto It = Tags.globalMatch(Text); It.hasNext();)
        {
            auto M = It.next();
            Append(QStringView(Text).sliced(At, M.capturedStart() - At));
            At = M.capturedEnd();
            auto Tag = M.captured(2).toLower();
            if (Tag == "br")
            {
                Result.text_ += '\n';
                continue;
            }
            if (!M.capturedView(1).isEmpty())
            {
                if (!Stack.isEmpty() && Stack.last().first == Tag.section('.', 0, 0))
                    Format = Stack.takeLast().second;
                continue;
            }
            if (Stack.size() >= 32)
                continue;
            auto Old = Format;
            if (Tag == "i")
                Format.setFontItalic(true);
            else if (Tag == "b")
                Format.setFontWeight(QFont::Bold);
            else if (Tag == "u")
                Format.setFontUnderline(true);
            else if (Tag == "font" || Tag.startsWith("c."))
            {
                const auto Name = Tag == "font" ? Color.matchView(M.capturedView(3)).captured(1) : Tag.mid(2);
                const auto Ink = QColor::fromString(Name);
                if (Ink.isValid())
                    Format.setForeground(Ink);
            }
            else
                continue;
            Stack.append({Tag.section('.', 0, 0), Old});
        }
        Append(QStringView(Text).sliced(At));
        return Result;
    }

    Script Parse(const QByteArray &Bytes, const QString &Encoding, const QString &Selector, bool Inspect)
    {
        if (Bytes.isEmpty() || Bytes.size() > MaxBytes)
            return {};
        Script Out;
        Out.encoding_ = Encoding;
        auto Text = decode(Bytes, Out.encoding_);
        if (Text.isEmpty())
            return {};
        if (Text.contains("<sync", Qt::CaseInsensitive))
        {
            parseSmi(Out, Text, Selector, Inspect);
            if (!Out.classes_.isEmpty())
            {
                Out.format_ = "SMI";
                return Out;
            }
        }
        bool Ass = Text.contains("[Events]", Qt::CaseInsensitive) || Text.startsWith("Dialogue:", Qt::CaseInsensitive);
        const bool Vtt = Text.trimmed().startsWith("WEBVTT", Qt::CaseInsensitive);
        if (Ass)
        {
            Out.format_ = Text.contains("[V4 Styles]", Qt::CaseInsensitive) ? "SSA" : "ASS";
            Out.source_ = Text;
        }
        if (Vtt)
            Out.format_ = "VTT";
        Cue Pending;
        QString Body;
        auto Flush = [&] {
            if (Pending.end_ && !Body.trimmed().isEmpty())
            {
                auto C = Plain(Body.trimmed());
                Pending.text_ = std::move(C.text_);
                Pending.formats_ = std::move(C.formats_);
                if (!Pending.text_.isEmpty())
                    Out.cues_.append(std::move(Pending));
            }
            Pending = {};
            Body.clear();
        };
        for (auto Line : QStringView(Text).tokenize(u'\n'))
        {
            if (Out.cues_.size() >= MaxCues || (Inspect && !Out.format_.isEmpty()))
                break;
            Line = Line.trimmed();
            if (Ass)
            {
                if (!Line.startsWith(u"Dialogue:", Qt::CaseInsensitive) || Line.size() > MaxLine)
                    continue;
                auto Fields = Line.sliced(9).toString().split(',');
                if (Fields.size() < 10)
                    continue;
                auto Start = stamp(Fields.at(1)), End = stamp(Fields.at(2));
                if (Start < 0 || End <= Start || End > MaxTimeMs)
                    continue;
                auto C = Plain(Fields.mid(9).join(','), true);
                C.start_ = Start;
                C.end_ = End;
                C.ass_ = Line.toString();
                Out.cues_.append(std::move(C));
                continue;
            }
            if (Line.isEmpty())
            {
                Flush();
                continue;
            }
            const auto Arrow = Line.indexOf(u"-->");
            if (Arrow >= 0)
            {
                Flush();
                const auto Right = Line.sliced(Arrow + 3).trimmed();
                const auto Space = Right.indexOf(u' ');
                const auto Start = stamp(Line.left(Arrow)), End = stamp(Space < 0 ? Right : Right.left(Space));
                if (Start < 0 || End <= Start || End > MaxTimeMs)
                    continue;
                Out.format_ = Vtt ? "VTT" : "SRT";
                Pending.start_ = Start;
                Pending.end_ = End;
                if (Vtt && Space >= 0)
                    vttSettings(Pending, Right.sliced(Space).left(256).toString());
            }
            else if (Pending.end_ && Body.size() < MaxLine)
            {
                if (!Body.isEmpty())
                    Body += '\n';
                Body += Line.left(MaxLine);
            }
        }
        Flush();
        return Out;
    }
} // namespace hc::video::subtitle

#include "stdafx.h"
#include "mediaConversion.hpp"

/// 모듈
#include "avSupport.hpp"
#include "inputRevision.hpp"
#include "commonLibs/layout/productLayout.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <Windows.h>
#include <libavfilter/version_major.h>

namespace hc::media
{
bool LoadRuntime(QString &Error)
{
    static const QString Failure = [] {
        const QDir Directory(QCoreApplication::applicationDirPath() + "/" + hc::layout::FfmpegLibraries);
        for (const auto *Name : {HC_AV_RUNTIME_DLLS})
        {
            const auto Path = QDir::toNativeSeparators(Directory.filePath(QString::fromLatin1(Name))).toStdWString();
            const auto Module = LoadLibraryExW(Path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!Module)
                return QObject::tr("FFmpeg 구성 요소 %1을 열 수 없습니다 (Windows %2).").arg(Name).arg(GetLastError());
            // 지연 로드된 필터 함수를 처음 호출하기 전에 호환되지 않는 DLL을 걸러 낸다.
            if (QLatin1StringView(Name).startsWith(QLatin1StringView("avfilter-"))) {
                const auto Version = reinterpret_cast<unsigned (*)()>(GetProcAddress(Module, "avfilter_version"));
                if (!Version || (Version() >> 16) != LIBAVFILTER_VERSION_MAJOR)
                    return QObject::tr("FFmpeg 구성 요소 %1의 버전이 맞지 않습니다.").arg(Name);
            }
        }
        return QString{};
    }();
    Error = Failure;
    return Error.isEmpty();
}
QStringList InputExtensions()
{
    static const QStringList Extensions = [] {
        QString Error;
        QStringList List;
        if (LoadRuntime(Error))
        {
            void *Cursor = nullptr;
            while (const auto *Format = av_demuxer_iterate(&Cursor))
            {
                if (Format->extensions)
                    List += QString::fromLatin1(Format->extensions).toLower().split(',', Qt::SkipEmptyParts);
                else if (Format->name)
                    List += QString::fromLatin1(Format->name).toLower().split(',', Qt::SkipEmptyParts);
            }
            // A few demuxers declare input aliases only in the FFmpeg format name.
            const QMap<QString, QStringList> Aliases{
                {"matroska", {"mkv", "mka", "mks", "webm"}}, {"asf", {"wma", "wmv"}}, {"mov", {"mp4", "m4a", "mov", "3gp"}},
                {"mpegts", {"ts", "mts", "m2ts"}},           {"mpeg", {"mpg"}},       {"ogg", {"ogg", "opus"}}};
            for (auto It = Aliases.cbegin(); It != Aliases.cend(); ++It)
                if (av_find_input_format(It.key().toLatin1()))
                    List += It.value();
        }
        List += "cue";
        for (const auto &F : QImageReader::supportedImageFormats())
            List += QString::fromLatin1(F);
        List.removeDuplicates();
        List.sort();
        return List;
    }();
    return Extensions;
}
std::vector<Encoder> Encoders(const QString &Codec)
{
    std::vector<Encoder> Result;
    QString Error;
    if (!LoadRuntime(Error))
        return Result;
    const auto *Descriptor = avcodec_descriptor_get_by_name(Codec.toLatin1().constData());
    if (!Descriptor)
        return Result;
    void *Cursor = nullptr;
    while (const auto *Implementation = av_codec_iterate(&Cursor))
        if (Implementation->id == Descriptor->id && av_codec_is_encoder(Implementation))
            Result.push_back({QString::fromLatin1(Implementation->name), QString::fromUtf8(Implementation->long_name)});
    std::stable_sort(Result.begin(), Result.end(),
                     [&](const Encoder &Left, const Encoder &Right) { return Left.name_ == Codec && Right.name_ != Codec; });
    return Result;
}
bool Probe(const QString &Path, Input &Result, QString &Error)
{
    if (!LoadRuntime(Error))
        return false;
    InputPin Pin(Path, true);
    if (Pin.Revision().isEmpty())
    {
        Error = QObject::tr("입력 파일을 읽을 수 없습니다. %1").arg(Path);
        return false;
    }
    InputFile File;
    const auto Code = File.Open(Path);
    if (Code < 0)
    {
        Error = AvError(Code);
        return false;
    }
    Result = {};
    Result.revision_ = Pin.Revision();
    Result.path_ = Path;
    Result.durationUs_ = File.context_->duration == AV_NOPTS_VALUE ? -1 : File.context_->duration;
    const AVDictionaryEntry *Tag = nullptr;
    while ((Tag = av_dict_iterate(File.context_->metadata, Tag)))
        Result.tags_.insert(QString::fromUtf8(Tag->key), QString::fromUtf8(Tag->value));
    for (unsigned I = 0; I < File.context_->nb_streams; ++I)
    {
        const auto *S = File.context_->streams[I];
        auto Type = S->codecpar->codec_type;
        if (Type != AVMEDIA_TYPE_AUDIO && Type != AVMEDIA_TYPE_VIDEO && Type != AVMEDIA_TYPE_SUBTITLE)
            continue;
        if (S->disposition & AV_DISPOSITION_ATTACHED_PIC)
            continue;
        Stream Track;
        Track.path_ = Path;
        Track.revision_ = Result.revision_;
        Track.index_ = int(I);
        Track.type_ = QString::fromLatin1(av_get_media_type_string(Type));
        Track.codec_ = QString::fromLatin1(avcodec_get_name(S->codecpar->codec_id));
        const auto *Lang = av_dict_get(S->metadata, "language", nullptr, 0);
        Track.language_ = Lang ? QString::fromUtf8(Lang->value) : QStringLiteral("und");
        Track.default_ = S->disposition & AV_DISPOSITION_DEFAULT;
        Result.streams_.push_back(std::move(Track));
    }
    if (Result.streams_.empty())
    {
        Error = QObject::tr("변환할 스트림이 없습니다.");
        return false;
    }
    return true;
}
QString SafeFileName(QString Name)
{
    Name = Name.trimmed();
    Name.replace(QRegularExpression(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]")), "_");
    Name.remove(QRegularExpression(QStringLiteral("[. ]+$")));
    static const QRegularExpression Device(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (Device.match(Name).hasMatch())
        Name.prepend('_');
    return Name.isEmpty() ? QStringLiteral("Track") : Name;
}
} // namespace hc::media

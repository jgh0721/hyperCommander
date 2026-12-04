#pragma once

#include <QStringList>
#include <QMap>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace hc::media
{
enum class Kind
{
    Video,
    Audio,
    Image,
    Cue
};
enum class Method
{
    Copy,
    Encode,
    Exclude
};
struct Stream
{
    QString path_, type_, codec_, language_, encoder_, revision_;
    int index_ = -1;
    bool default_ = false;
    Method method_ = Method::Copy;
};
struct Input
{
    QString path_, revision_;
    qint64 durationUs_ = -1;
    std::vector<Stream> streams_;
    QMap<QString, QString> tags_;
};
struct Output
{
    Kind kind_ = Kind::Audio;
    QString source_, destination_, format_, codec_, encoder_, cuePath_;
    QMap<QString, QString> inputRevisions_;
    std::vector<Stream> streams_;
    QMap<QString, QString> tags_;
    int sampleRate_ = 0, channels_ = 0, bitRate_ = 0, imageQuality_ = 85;
    bool lossless_ = false;
    qint64 beginCd_ = 0, endCd_ = -1, durationUs_ = -1;
};
struct CueTrack
{
    QString source_, number_, title_, artist_, album_, albumArtist_, date_, genre_;
    qint64 beginCd_ = 0, endCd_ = -1;
};
enum class CueFilePaths { Any, WithinSheetDirectory };
struct Encoder
{
    QString name_, description_;
};
bool LoadRuntime(QString &Error);
QStringList InputExtensions();
std::vector<Encoder> Encoders(const QString &Codec);
bool Probe(const QString &Path, Input &Result, QString &Error);
bool ReadCue(const QString &Path, std::vector<CueTrack> &Tracks, QString &Error,
             CueFilePaths FilePaths = CueFilePaths::Any);
QString SafeFileName(QString Name);

class Conversion
{
  public:
    virtual ~Conversion() = default;
    // Called on the job worker. Each advance processes one bounded input block.
    virtual bool Advance(bool &Finished, qint64 &PositionUs, QString &Error) = 0;
    virtual QString Details() const = 0;
};
std::unique_ptr<Conversion> OpenConversion(const Output &Plan, const QString &TemporaryPath, QString &Error);
} // namespace hc::media

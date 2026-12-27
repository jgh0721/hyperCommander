#pragma once
#include "contract/videoTypes.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"
#include <QImage>
#include <QObject>
#include <thread>
#include <mutex>

namespace hc::video
{
    // HCR1 Event(seq=1,2,...) contains version, compact JSON and size. Nonempty
    // images follow as HCR1 Data(request=event sequence, stream=1, seq=byte offset).
    // Both ends use a single cancellable I/O worker, separate from the GUI.
    struct Packet
    {
        QJsonObject json_;
        QImage image_;
        Surface surface_;
    };
    inline constexpr bool IsPlaybackControl(Action A)
    {
        return A == Action::Play || A == Action::Pause || A == Action::Toggle || A == Action::Stop ||
               A == Action::SeekBy || A == Action::SeekTo || A == Action::SetVolume || A == Action::SetMuted;
    }
    inline constexpr bool IsSessionPreference(Action A)
    {
        return A == Action::SetVolume || A == Action::SetMuted || A == Action::SetRate || A == Action::SetEndAction ||
               A == Action::SetSubtitleStyle || A == Action::SetAudioDevice;
    }
    inline QString VideoReadyEventName(const remote::Scope &Scope)
    {
        return QStringLiteral("Local\\HyperCommander.Video.v1.") + Scope.name_ + QStringLiteral(".ready");
    }
    inline QString VideoStartRequestName(const remote::Scope &Scope)
    {
        return VideoReadyEventName(Scope) + QStringLiteral(".request");
    }
    void WarnChannel(bool Server, const char *Reason, const QJsonObject &Message = {}, qint64 Size = -1,
                     DWORD Error = GetLastError());
    bool ValidPipSettings(const QJsonValue &Value);
    bool ReadHeader(const remote::Frame &Frame, quint64 Expected, Packet &Out, bool AllowImage);
    bool WritePacket(remote::Pipe &Pipe, Packet Data, quint64 Seq, std::stop_token Stop = {});

    class Channel final : public QObject
    {
        Q_OBJECT
      public:
        explicit Channel(QObject *Parent);
        ~Channel() override;
        void Connect(const QString &Config, bool Launch, bool Child);
        void Accept(std::unique_ptr<remote::Pipe> Pipe);
        void Post(Packet Data);
        void Stop();
      signals:
        void Absent();
        void Connected(qint64 Pid);
        void Received(hc::video::Packet Data);
        void Disconnected();

      private:
        void run(std::unique_ptr<remote::Pipe> Pipe, bool Server, std::stop_token Stop);
        bool server_ = false;
        std::mutex mutex_;
        QList<Packet> queue_;
        qint64 bytes_ = 0;
        remote::Handle wake_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
        std::jthread thread_;
    };
} // namespace hc::video

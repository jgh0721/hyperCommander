#pragma once
#include "../wire/protocol.hpp"
#include <qt_windows.h>
#include <QDeadlineTimer>
namespace hc::remote
{
    struct Handle
    {
        HANDLE value_ = nullptr;
        explicit Handle(HANDLE Value = nullptr) : value_(Value) {}
        ~Handle()
        {
            if (*this)
                CloseHandle(value_);
        }
        Handle(Handle &&Other) noexcept : value_(std::exchange(Other.value_, nullptr)) {}
        Handle &operator=(Handle Other) noexcept
        {
            std::swap(value_, Other.value_);
            return *this;
        }
        explicit operator bool() const { return value_ && value_ != INVALID_HANDLE_VALUE; }
    };
    enum class PipeEndpoint { Remote, Video };
    struct Scope
    {
        QString root_, config_, name_, role_;
        PipeEndpoint endpoint_ = PipeEndpoint::Remote;
        static std::optional<Scope> Current(const QString &Config, PipeEndpoint Target = PipeEndpoint::Remote);
        QString Pipe() const;
        QString Gate() const;
        bool Ready() const;
    };
    struct Pipe
    {
        Handle file_, process_;
        QString role_, instance_;
        Decoder decoder_;
        QList<Frame> queue_;
        bool Send(const Frame &F, std::stop_token Stop = {});
        bool Receive(Frame &F, QDeadlineTimer Deadline, std::stop_token Stop = {});
        bool Alive() const;
        bool Transfer(void* Data, DWORD Size, bool Write, QDeadlineTimer Deadline, std::stop_token Stop);
        bool Available() const;
        ~Pipe();
        bool Wait(HANDLE Wake, DWORD Timeout);

      private:
        bool arm();
        bool collect();
        Handle ready_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        OVERLAPPED read_{};
        Handle sent_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::array<char, HeaderSize + MaxData> buffer_;
        bool reading_ = false;
        qint64 queued_ = 0;
    };
    bool VerifyBroker(HANDLE File, const Scope& S, const QString& Instance);
    Handle Listen(const Scope &S, bool First);
    std::unique_ptr<Pipe> Accept(Handle &Listener, const Scope &S, QDeadlineTimer Deadline, std::stop_token Stop = {});
    std::unique_ptr<Pipe> Connect(const Scope &S, QDeadlineTimer Deadline, std::stop_token Stop = {}, bool* ExistingOnlyAbsent = nullptr);
    Offer Capabilities(QString Role, QString Instance);
    bool TrustedFile(const QString &Root, const QString &Relative);
} // namespace hc::remote

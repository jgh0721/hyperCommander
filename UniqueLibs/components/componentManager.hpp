#pragma once
#include <QJsonObject>
#include <QString>
#include <functional>
#include <memory>
#include <stop_token>

namespace hc::components
{
    enum class Id { ExifTool, XmpToolkit, Chromaprint };
    struct Lease {
        QString executable_;
        std::shared_ptr<void> locks_;
        explicit operator bool() const { return !executable_.isEmpty() && bool(locks_); }
    };

    class ComponentManager final
    {
    public:
        explicit ComponentManager(Id Component, const QString& Libraries = {});
        QString Directory() const;
        QString Version() const;
        bool Published() const;
        QString Install(bool Consent, std::stop_token Stop = {}, const std::function<void(qint64,qint64)>& Progress = {}) const;
        Lease Acquire() const;
        QString Remove() const;
        QString Recover() const;
#ifdef HC_COMPONENT_TEST
        void InjectFixture(QJsonObject Manifest);
#endif
    private:
        Lease verify(const QString& Folder, QString* Error = nullptr) const;
        QString recoverLocked() const;
        QString discard(const QString& Folder) const;
        QString libraries_;
        QJsonObject pin_;
        bool fixture_=false;
    };
}

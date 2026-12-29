#pragma once

/// 고유 라이브러리
#include "bookChannel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QCoreApplication>
#include <QQueue>
#include <QSet>

namespace hc::document::book
{
    inline bool Matches(const QJsonObject& Config, const QJsonObject& Value)
    {
        return !Config.isEmpty() && Config[Binding] == Value[Binding] && Config[VolumeId] == Value[VolumeId];
    }

    inline bool Valid(const QJsonObject& Value)
    {
        const auto Type = Value[Kind].toString();
        return Value[Version].toInt() == ProtocolVersion && !Value[VolumeId].toString().isEmpty()
            && !Value[Binding].toString().isEmpty()
            && (Type == "comic" || Type == "webtoon" || Type == "pdf" || Type == "epub");
    }

    inline QString WebtoonStatus(const QJsonObject& Config, int PageNumber, int Count)
    {
        const auto Format = Config[Episodic].toBool() ? QCoreApplication::translate("DocumentTab", "%1 / %2화")
                                                       : QCoreApplication::translate("DocumentTab", "쪽 %1 / %2");
        return Format.arg(PageNumber).arg(Count);
    }

    inline bool PrivateEpub(const QJsonObject& State)
    {
        return State["readingProfile"].toObject()[PrivateReading].toBool() || State["profile"].toObject()[PrivateReading].toBool()
            || State["annotationsTransient"].toBool();
    }

    inline bool StableEpub(const QJsonObject& State)
    {
        return State["status"] == "ready" && State["readingStateLoaded"].toBool()
            && !State["readingStateRestoring"].toBool() && !State["readerBusy"].toBool()
            && !State["settingsBusy"].toBool() && !State["readerAction"].toObject()["busy"].toBool()
            && !State[Locator].toString().isEmpty();
    }

    inline QJsonObject EpubPosition(const QJsonObject& State)
    {
        const int Index = State["chapterIndex"].toInt(-1), Count = State["chapterCount"].toInt();
        if (!StableEpub(State) || PrivateEpub(State) || Index < 0 || Index >= Count || !State[Progress].isDouble()) return {};
        return {{Page, Index}, {PageCount, Count}, {PageName, State["chapterTitle"].toString()},
            {Locator, State[Locator]}, {Progress, qBound(0., State[Progress].toDouble(), 1.)}};
    }

    // 폴링 사이의 여러 입력도 모두 남긴다. 확인은 같은 권의 맨 앞 사건만 뺀다.
    class Session
    {
    public:
        bool Configure(const QJsonObject& Value)
        {
            if (!Valid(Value) || retired_.contains(Value[Binding].toString())) return false;
            if (config_[Binding] == Value[Binding]) {
                if (!Matches(config_, Value) || config_[Kind] != Value[Kind]) return false;
                for (auto Key : {Title, Previous, Next, Rating, Cover, HostShortcuts})
                    config_.insert(Key, Value[Key]);
                return true;
            }
            if (!config_.isEmpty()) retired_.insert(config_[Binding].toString());
            config_ = Value;
            events_.clear();
            snapshot_ = {};
            sequence_ = 0;
            return true;
        }

        const QJsonObject& Config() const { return config_; }
        void Push(QLatin1StringView Action, QJsonObject Data = {})
        {
            Data.insert("action", Action);
            Data.insert(Seq, ++sequence_);
            events_.enqueue(Data);
        }
        bool Acknowledge(const QJsonObject& Value)
        {
            if (events_.isEmpty() || !Matches(config_, Value) || Value[Ack] != events_.head()[Seq]) return false;
            events_.dequeue();
            return true;
        }

        QJsonObject Publish(QJsonObject Value)
        {
            Value.insert(Version, ProtocolVersion);
            Value.insert(VolumeId, config_[VolumeId]);
            Value.insert(Binding, config_[Binding]);
            if (!events_.isEmpty()) Value.insert(Event, events_.head());
            Value.insert(Seq, snapshot_.value(Seq));
            if (snapshot_ != Value) {
                Value.insert(Seq, ++sequence_);
                snapshot_ = std::move(Value);
            }
            return snapshot_;
        }

    private:
        QJsonObject config_, snapshot_;
        QQueue<QJsonObject> events_;
        QSet<QString> retired_;
        int sequence_ = 0;
    };
}

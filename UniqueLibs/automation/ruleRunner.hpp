#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/scripting/scriptApi.hpp"
#include "commonLibs/meta/metaTypes.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QJsonArray>
#include <stop_token>

namespace hc::rules
{
    struct Rule
    {
        QString source_, destination_;
        QByteArray script_;
        QStringList actions_;
        QString conflict_ = "skip";
        QJsonObject companions_;
        int version_ = 1;
        bool imported_ = false;
        QByteArray definition_;
        QStringList roots_;
        QJsonArray routes_;
        bool reportScope_ = false;
        QStringList Roots() const { return roots_.isEmpty() ? QStringList{source_} : roots_; }
        QString SourceFor(const QString& Path) const;
        QString Destination(int Index) const;
        QString Conflict(int Index) const;
    };

    struct Approval
    {
        QByteArray hash_;
        qint64 expires_ = 0;
    };

    struct Item
    {
        QString action_, target_, note_;
        meta::FileKey source_;
        std::optional<meta::FileKey> existing_;
        QList<meta::Change> changes_;
        int group_ = 0;
        bool companion_ = false;
        QByteArray parent_;
        int rule_ = 0;
        bool outside_ = false, numbered_ = false;
    };

    class Plan
    {
    public:
        const Rule& Spec() const { return rule_; }
        const QList<Item>& Items() const { return items_; }
        QString Run() const { return run_; }
        QByteArray Hash() const { return seal_; }
        QString Check() const;
        qint64 Hits() const { return hits_; }
        qint64 Reads() const { return reads_; }
        bool SameRows(const Plan& Other) const;
    private:
        QByteArray rowDigest() const;
        qint64 hits_=0,reads_=0;
    public:
        bool Current(const Item& Entry) const;
    private:
        friend class Session;
        QByteArray digest() const;
        Rule rule_;
        Approval approval_;
        QString run_;
        QList<Item> items_;
        QByteArray seal_;
    };

    struct Options
    {
        QString config_;
        bool memoryOnly_ = true, prefetch_ = false;
        std::stop_token stop_;
        std::function<script::ScriptValue(const QString&,const QString&,const QString&)> wdx_;
        std::function<void(int)> progress_;
        std::function<void(const QString&)> output_;
    };

    // A session belongs to a single evaluation. No job service or writer is
    // reachable from Simulate. Only an explicitly committed plan may leave it.
    storage::Result<Approval> Approve(Rule& Spec, qint64 Expires);
    storage::Result<Plan> Simulate(const Rule& Spec, const Approval& Ticket, Options Run = {});
    script::RuleCall ManualReads(const QString& Root, Options Run);
}

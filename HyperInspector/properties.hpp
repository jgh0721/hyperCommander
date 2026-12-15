#pragma once
#include <QJsonArray>
#include <QPointer>
#include <QWidget>
#include <optional>

namespace hc::inspector
{
    struct Field
    {
        QString group_, name_, source_;
        QVariant value_;
        std::function<bool(const QVariant&)> set_;
        int min_ = 0, max_ = 10000;
        QStringList choices_;
        QJsonObject Describe() const;
    };
    using Fields = QList<Field>;
    Fields Describe(QObject* Object, bool Content);
    QWidget* Inspectable(QWidget* Widget);
    bool Sensitive(const QWidget* Widget);
    QString Display(const QVariant& Value);

    class Changes
    {
        struct Item {
            QPointer<QObject> target_;
            QString key_;
            QVariant before_, after_;
            qintptr document_ = 0;
            bool inherit_ = false;
            int batch_=0;
            std::optional<QPalette> palette_;
        };
        QList<Item> history_, undone_;
        static bool apply(Item& Entry, bool Forward);
    public:
        bool Dynamic(QObject* Target, QString Name, QVariant Value, QVariant Expected);
        bool Replay(const QJsonArray& Rows, const QList<QPointer<QObject>>& Candidates);
        bool Set(QObject* Target, const QString& Key, const QString& Expected, const QString& Text, bool Content);
        bool Undo();
        bool Redo();
        bool Reset(QObject* Target,const QString& Key);
        int Restore();
        QJsonArray List(bool Content) const;
    };
}

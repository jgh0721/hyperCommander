#pragma once
#include "HyperCommanderBuiltInPlugin/HyperTag/backend/heifModule.hpp"
#include <QTabWidget>

class QLabel;
namespace hc::tag
{
    class TagSettingsPage final : public QTabWidget
    {
        Q_OBJECT
    public:
        explicit TagSettingsPage(QWidget* Parent);
        void Build(QWidget* General);
        void Load(const QJsonObject& Tags);
        QJsonObject Store(QJsonObject Tags) const;
        bool ApplyApproval();
    signals:
        void edited();
        void keyboardRequested();
        void pluginsRequested();
        void noticesRequested();
    private:
        void refreshApproval();
        void chooseReplacement();
        void editFields(const QString& Key);
        QJsonObject quick_;
        QLabel* approvalLabel_=nullptr;
        std::optional<HeifApproval> approval_;
    };
}

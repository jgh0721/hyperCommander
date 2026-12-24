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
        void ShowComics();
    signals:
        void edited();
        void keyboardRequested();
        void pluginsRequested();
        void noticesRequested();
    private:
        void refreshApproval();
        void chooseReplacement(TagEngine Engine);
        void checkFingerprint();
        void editFields(const QString& Key);
        QJsonObject quick_;
        QLabel* approvalLabel_=nullptr;
        QLabel* fingerprintLabel_=nullptr;
        std::optional<EngineApproval> approval_,fingerprintApproval_;
        int checkGeneration_=0;
    };
}

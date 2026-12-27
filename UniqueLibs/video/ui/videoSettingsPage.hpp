#pragma once
#include <QJsonObject>
#include <QWidget>
#include <functional>

class QBoxLayout;

namespace hc::video
{
    class VideoSettingsPage final : public QWidget
    {
        Q_OBJECT
      public:
        explicit VideoSettingsPage(QWidget *Parent = nullptr);
        void Load(const QJsonObject &Video);
        QJsonObject Save(QJsonObject Video = {}) const;
        void SetChanged(std::function<void()> Callback) { changed_ = std::move(Callback); }

      private:
        void resizeEvent(QResizeEvent *E) override;
        void changed();
        std::function<void()> changed_;
        QJsonObject subtitle_;
        QList<QWidget *> fields_;
        QBoxLayout *columns_ = nullptr;
        bool loading_ = false;
    };
} // namespace hc::video

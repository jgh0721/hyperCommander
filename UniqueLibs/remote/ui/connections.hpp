#pragma once
#include "questions.hpp"
#include <QWidget>
#include <QMap>

class QTreeWidget;
class QTabWidget;
class QListWidget;
class QComboBox;
class QPushButton;
class QLabel;
class QLineEdit;
class QGridLayout;
namespace fm::ui
{
    class Card;
}

namespace hc::remote::ui
{
    class Connections final : public QWidget
    {
        Q_OBJECT
      public:
        explicit Connections(QString Config, QWidget *Parent);
        void Load(QJsonObject Section);
        QJsonObject Draft() const
        {
            return draft_;
        }
        void Committed();
        void Add();
        QString FocusInvalid();
        using Broker = std::function<void(const Request &, ResultHandler)>;
        void SetBroker(Broker Handler)
        {
            broker_ = std::move(Handler);
        }
        void SessionUpdate(QString Id, const Frame &F);
        bool HasClient() const
        {
            return bool(client_);
        }
      signals:
        void Changed();

      private:
        Broker broker_;
        void submit(Request R, ResultHandler Done);
        void Status(QString Id, QString State);
        void showStatus(const QString &Id);
        void makeTabs();
        QGridLayout *tab(QString Title);
        void field(QGridLayout *Grid, QString Label, QString Key, QWidget *Control);
        void edit(QString Path, QJsonValue Value);
        void select(QString Id);
        void refresh(QString Preferred);
        void append(QJsonObject Item);
        void remove();
        void importFile();
        void auth(const QJsonArray &Methods);
        void saveAuth();
        void inspect();
        void test();
        std::shared_ptr<Client> connection();
        QJsonObject item(QString Id) const;
        QTreeWidget *tree_;
        QLineEdit *filter_;
        QPushButton *duplicate_, *delete_, *test_, *forget_;
        fm::ui::Card *list_, *editor_;
        QTabWidget *tabs_;
        QListWidget *methods_;
        QLabel *result_, *resultInfo_, *resultDot_, *trust_;
        QMap<QString, QWidget *> fields_;
        QMap<QString, QString> status_, testStatus_;
        QMap<QString, QMap<int, QJsonObject>> inactive_;
        QJsonObject draft_, saved_;
        QString config_, current_, agent_;
        std::shared_ptr<Client> client_;
        bool loading_ = false;
        quint64 testing_ = 0, inspection_ = 0;
    };
} // namespace hc::remote::ui

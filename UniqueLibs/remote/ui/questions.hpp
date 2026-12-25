#pragma once
#include "commonLibs/remote/client/client.hpp"
#include <QJsonObject>
#include <QDialog>
#include <functional>

namespace hc::remote::ui
{
    QString KeyType(QString Algorithm);
    using ResultHandler = std::function<void(const Frame &)>;
    using ForgetHandler = std::function<void(QWidget *, QString)>;

    // Use a separate application-owned client per configuration. Only the requesting
    // window consumes a ticket. Completion, prompts and events run on the GUI thread.
    void Watch(QWidget *Owner, std::shared_ptr<Client> Connection, Ticket Call, QJsonObject Profiles, ResultHandler Done,
               ResultHandler Event = {}, ForgetHandler Forget = {});
    QDialog *Question(QWidget *Owner, const Frame &Prompt, const QJsonObject &Profile, ResultHandler Answer,
                      ForgetHandler Forget = {});
    void ForgetTrust(QWidget *Owner, std::shared_ptr<Client> Connection, QString Id, std::function<void()> Refresh = {});
} // namespace hc::remote::ui

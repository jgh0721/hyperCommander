#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QDialog>
#include <functional>
#include <memory>
#include <optional>

namespace hc::remote { class Client; }
namespace hc::remote::peer { class Model; }
namespace hc::remote::peer::ui
{
// Caller owns the returned window. Registration completes only after key authentication.
QDialog* IssueCode(QWidget* Owner, Model* Host);
QDialog* AddComputer(QWidget* Owner, std::shared_ptr<Client> Connection, std::function<void(QString)> Registered);
QDialog* Original(QWidget* Owner, QString Computer, QString Path, std::optional<quint64> Bytes, bool LargeOnly,
    std::function<void(bool)> Remember);
}

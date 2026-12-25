#pragma once

/// 모듈
#include "../host/model.hpp"
#include "questions.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/admin/approval.hpp"
#include "commonLibs/remote/storage/computers.hpp"

namespace hc::remote::peer::ui
{
// The caller supplies the original job and drive mapping from the authenticated session.
// A new approval is required for a changed request or any additional items.
struct Plan
{
    Computer pc_;
    QStringList roots_;
    admin::Job job_;
    qint64 generation_ = 0;
};

enum class Choice { Skip, Cancel, Request };
QDialog* Enroll(QWidget* Owner, Model* Host);
QDialog* Missing(QWidget* Owner, const Plan& Pending, std::function<void(Choice)> Answer);
QDialog* Confirm(QWidget* Owner, Plan Pending, std::function<void(Plan)> Confirmed);
using AdminResult = std::function<void(QString, QByteArray)>;
void Approve(QWidget* Owner, std::shared_ptr<Client> Connection, Plan Pending, AdminResult Result);
}

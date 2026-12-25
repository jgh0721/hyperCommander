#pragma once

/// 모듈
#include "runtime/session.hpp"

class QLabel;
class QWidget;

namespace hc::compare
{
    // A conflicted disk-backed document retains its edits until a verified replacement completes.
    using SaveEditedDocument = std::function<Snapshot(Snapshot, const Budget &)>;
    void ReviewRemoteSave(QWidget *Owner, QLabel *Status, const Snapshot &Source, QString Error,
        SaveEditedDocument Save, std::function<void(const Snapshot &)> Installed);
}

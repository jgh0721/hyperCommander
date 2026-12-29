#pragma once

#include <QString>

class QLineEdit;
class QWidget;

namespace hc::ui {
void RehostPathCompletions(QWidget* Tree);
// BaseDirectory is captured from the operation's panel, never the process cwd.
void InstallNativePathCompletion(QLineEdit* Editor, const QString& BaseDirectory, bool IncludeFiles = true);
}

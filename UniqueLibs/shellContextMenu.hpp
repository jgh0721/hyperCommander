#pragma once

#include <QStringList>
#include <functional>

// Product items placed above the shell verbs: label and action.
using ShellMenuExtras = QList<QPair<QString, std::function<void()>>>;
bool OpenShellContextMenuForObjects(const QStringList& Paths, int X, int Y, void* ParentWindow, const ShellMenuExtras& Extras = {});

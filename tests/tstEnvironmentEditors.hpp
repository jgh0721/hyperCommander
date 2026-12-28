#pragma once
#include <QObject>
class EnvironmentEditorTests final : public QObject
{
    Q_OBJECT
private slots:
    void restoreInput();
    void draftAndReadOnly();
    void variantsAndMask();
    void pathKeyboardAndMoves();
    void folderProbeIsInjected();
};

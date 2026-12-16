#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>

class ScintillaQtDirectBackend;
class QDialog;
class QWidget;

class ScriptEditorTests final : public QObject
{
    Q_OBJECT
private slots:
    void catalog();
    void language();
    void simulation();
    void roundTrip();
    void editorUi();
private:
    void capture(QDialog* Dialog,ScintillaQtDirectBackend* Engine,QWidget* Popup,QString State,bool Dark);
};

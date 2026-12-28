#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/ui/pathListEditor.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmfilelist/PathValueEditor.h>
#include <fmwidgets/DialogWidgets.h>
#include <fmwidgets/ValueInputs.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QPointer>
#include <QJsonObject>
#include <algorithm>
#include <QPushButton>

namespace hc::ui {
// 레지스트리와 환경 변수의 Path 편집기는 같은 목록과 원문 입력 칸을 쓴다.
inline QJsonObject CapturePathCaret( const PathListEditor* Path )
{
    const auto* List = Path->findChild<fm::filelist::PathValueEditor*>( "hc.pathList.rows" );
    const auto* Entry = Path->findChild<fm::ui::PathEdit*>( "hc.pathList.entry" );
    const auto* Raw = Path->findChild<QLineEdit*>( "hc.pathList.raw" );
    if( !List || !Entry || !Raw ) return {};
    const bool Text = Path->focusProxy() == Raw;
    return {{"raw", Text}, {"row", Text ? -1 : List->currentIndex().row()},
            {"cursor", Text ? Raw->cursorPosition() : Entry->lineEdit()->cursorPosition()}};
}

inline void RestorePathCaret( PathListEditor* Path, const QJsonObject& State )
{
    if( State.isEmpty() ) return;
    auto* List = Path->findChild<fm::filelist::PathValueEditor*>( "hc.pathList.rows" );
    auto* Entry = Path->findChild<fm::ui::PathEdit*>( "hc.pathList.entry" );
    auto* Raw = Path->findChild<QLineEdit*>( "hc.pathList.raw" );
    auto* Toggle = Path->findChild<QPushButton*>( "hc.pathList.textMode" );
    if( !List || !Entry || !Raw || !Toggle ) return;
    const bool Text = State["raw"].toBool();
    if( Text != ( Path->focusProxy() == Raw ) )
    {
        // 전환 단추는 포커스를 옮기므로 복원 중에는 원래 입력 칸으로 돌려놓는다.
        QPointer<QWidget> Focus = QApplication::focusWidget();
        Toggle->click();
        if( Focus ) Focus->setFocus( Qt::OtherFocusReason );
    }
    const int Row = State["row"].toInt();
    if( Row >= 0 && Row < Path->Model()->rowCount() ) List->setCurrentIndex( Path->Model()->index( Row ) );
    auto* Field = Text ? Raw : Entry->lineEdit();
    Field->setCursorPosition( std::clamp( State["cursor"].toInt(), 0, int( Field->text().size() ) ) );
}
}

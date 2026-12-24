#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QStringList>

// 웹 사이트를 보여 주는 모드( 인자 --site ). 호스트는 hc::comic::ComicBrowser 다.
//
// 사용자가 직접 보고 누르는 브라우저다. 주소는 호스트가 준 것과 사용자가 누른 링크로만 바뀌고, 페이지의 값은
// 호스트가 준 읽기 스크립트로 페이지가 뜬 뒤에 한 번 읽는다. 쿠키와 캐시는 디스크에 남기지 않는다.
//
// 호스트 → 여기: attached · focus · reader · open · back · forward · reload · stop · close
// 여기 → 호스트: ready · loading · url · page · link · escape · error
int RunSiteBrowser( QApplication& App, const QStringList& Args );

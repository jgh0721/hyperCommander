#pragma once

/// 모듈
#include "../view/view.hpp"

namespace hc::remote::peer
{
// 이 PC 안에서 이름, 글자, 상위 작업 공간을 찾아 맞는 줄만 보낸다. 요청 하나가 폴더 하나 아래만 본다.
//
// fs.find {1: 폴더 URI, 2: "names" | "text" | "above", 3: 찾을 말, 4: 선택 비트, 5: 뺄 이름, 6: 포함, 7: 제외, 8: 결과 수}
//   사건 {1: "fs.find", 2: [줄]}, {1: "fs.progress", 2: 본 항목 수, 3: 찾은 수}
//   응답 {1: 멈춘 까닭(0 끝까지, 1 결과 수, 2 시간), 2: 본 항목 수, 3: 읽지 못한 항목 수}
// 폴더와 파일마다 접속 정책을 다시 확인하고 바로 가기(재분석 지점)는 따라가지 않는다.
void EnableFind(Options& Config, ViewAuthority Find);
}

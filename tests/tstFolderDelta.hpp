#pragma once

// 폴더 변경 증분 반영(부모 포인터 변경분) 검증 시험. 공개 동작(IndexCatalog 검색 결과·Stats·Folder, NameIndex::Build)만 비교하므로
// 추적 루프·변경분 구조를 바꿔도 그대로 쓴다. 환경 변수는 tstFolderDelta.cpp 머리의 설명을 본다.
namespace hc::index::tests
{
    void FolderDeltaRebuildKeepsContent();  // ④ 재구축이 정해진 배치의 파일 본문 변경이 재구축 전에 본문 검색에 보임
    void FolderDeltaRandom();               // 무작위 폴더·파일 변경 뒤 IndexCatalog 결과 = 같은 트리를 새로 만든 색인(NameIndex::Build)
    void FolderDeltaScenario();             // 설계 §9 시나리오 측정(HC_FOLDER_DELTA_SCENARIO가 있을 때만)
}

#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <span>
#include <string>
#include <string_view>

namespace hc::script
{
    struct ApiEntry
    {
        std::string_view name_, params_, result_, mode_, description_, arguments_, example_;
        // Stable private implementation and allowed host methods. Lua only sees name_.
        std::string_view implementation_, methods_;
        constexpr bool Allowed(bool Rule) const { return mode_=="both" || mode_==(Rule ? "rule" : "manual"); }
    };

    inline constexpr ApiEntry Catalog[] = {
        {"hc.meta.read","f","table","both","파일의 정규화한 메타데이터를 읽습니다.","f · 순회에서 받은 파일. 다중값은 배열이고 날짜는 ISO 형식입니다.","local m = hc.meta.read(f)","hc.meta.read","meta.read"},
        {"hc.meta.readMany","items, cursor?","table","both","여러 파일을 한 페이지씩 읽습니다.","items · 파일 배열 / cursor · 이전 페이지의 next. 같은 배열을 전달합니다.","local page = hc.meta.readMany({f})","hc.meta.readMany","meta.readMany"},
        {"hc.meta.raw","f","table","both","원본 키와 값을 배열로 읽습니다.","f · 순회한 파일. 각 원소에 key와 values가 있습니다.","local keys = hc.meta.raw(f)","hc.meta.raw","meta.raw"},
        {"hc.fs.walk","root, opt?","function","both","승인한 폴더를 순회합니다.","root · hc.args.source 또는 승인 폴더 / opt · recurse로 하위 폴더를 포함합니다.","for f in hc.fs.walk(hc.args.source) do hc.log(f.name) end","hc.fs.walk","fs.walk.open,fs.walk.next"},
        {"hc.fs.companions","f","table","both","딸린 파일 목록을 읽습니다.","f · 순회한 파일 또는 수동 선택 핸들","local files = hc.fs.companions(f)","hc.fs.companions","fs.companions"},
        {"hc.path.sanitize","value","string","both","파일 이름으로 쓸 수 없는 문자를 바꿉니다.","value · 경로 한 조각","local safe = hc.path.sanitize(f.name)","hc.path.sanitize","path.sanitize"},
        {"hc.path.join","...","string","both","경로 조각을 슬래시로 연결합니다.","... · 경로 조각. 계획의 목적지는 상대 경로입니다.","local dest = hc.path.join('Music', f.name)","hc.path.join",""},
        {"hc.path.expand","pattern, values","string","both","경로 토큰을 값으로 치환합니다.","pattern · 경로 서식 / values · 토큰별 값. 00은 두 자리 숫자입니다.","local dest = hc.path.expand('{n:00}/{file}', {n=1,file=f.name})","hc.path.expand",""},
        {"hc.path.splitExt","path","string, string","both","확장자를 분리합니다.","path · 파일 이름 또는 경로","local stem, ext = hc.path.splitExt(f.name)","hc.path.splitExt",""},
        {"hc.wdx","name","Wdx","both","승인된 WDX 공급자를 선택합니다.","name · 플러그인 이름","local provider = hc.wdx('Media')","hc.wdx",""},
        {"wdx:get","f, field","any","both","WDX 열 값을 조회합니다.","f · 파일 / field · 공급자 열 이름 또는 ID","local value = hc.wdx('Media'):get(f, 'Title')","wdx:get","wdx.get"},
        {"hc.log","text","boolean","both","출력 탭에 메시지를 표시합니다.","text · 출력할 문자열. 민감한 내용은 넣지 마세요.","hc.log('검사 완료')","hc.log","log"},
        {"hc.plan.new","opt?","Plan","rule","새 실행 계획을 만듭니다.","opt · 이름과 규칙 화면에서 승인한 충돌 정책. 실행마다 한 번 생성합니다.","local plan = hc.plan.new()","hc.plan.new","plan.new"},
        {"plan:move","src, dest, opt?","Plan","rule","계획에 이동 작업을 기록합니다.","src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.","plan:move(f, f.name)","plan:move",""},
        {"plan:copy","src, dest, opt?","Plan","rule","계획에 복사 작업을 기록합니다.","src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.","plan:copy(f, f.name)","plan:copy",""},
        {"plan:rename","src, dest, opt?","Plan","rule","계획에 이름 바꾸기 작업을 기록합니다.","src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.","plan:rename(f, f.name)","plan:rename",""},
        {"plan:setTags","f, fields","Plan","rule","바뀐 태그 필드만 기록합니다.","f · 파일 / fields · 필드 이름과 새 값. 빈 배열은 삭제입니다.","plan:setTags(f, {title='봄'})","plan:setTags",""},
        {"plan:skip","f, reason","Plan","rule","건너뛸 이유를 남깁니다.","f · 파일 / reason · 사유","plan:skip(f, '태그 없음')","plan:skip",""},
        {"plan:note","text","Plan","rule","계획에 설명을 추가합니다.","text · 메모","plan:note('음악 파일')","plan:note",""},
        {"plan:append","batch","boolean","rule","현재 순번의 동작 묶음을 추가합니다.","batch · run, seq, items가 있는 표. seq는 1부터 순서대로 증가합니다.","plan:append({run=plan.run,seq=1,items={{action='note',value='메모'}}})","plan:append","plan.append"},
        {"plan:commit","","string","rule","계획을 봉인하고 핸들을 반환합니다.","실제 변경은 미리보기 확인 후에만 진행됩니다.","return plan:commit()","plan:commit","plan.commit"},
        {"hc.capture","","table","manual","현재 탭과 선택을 기록합니다.","반환된 핸들은 이 실행에서만 유효합니다.","hc.capture()","hc.capture",""},
        {"hc.invoke","context, command, parameters?","string","manual","허용한 명령을 실행합니다.","context · 탭 핸들 / command · 명령 ID / parameters · 인자 표","hc.invoke(context, command, parameters)","hc.invoke",""},
        {"hc.release","handle","boolean","manual","핸들을 해제합니다.","handle · 이 실행에서 받은 핸들","hc.release(handle)","hc.release",""},
        {"hc.call","method, args?","table","manual","호스트에 요청하고 성공 여부와 결과를 받습니다.","method · 메서드 이름 / args · 인자 표","hc.call(method, args)","hc.call",""},
        {"hc.request","method, args?","any","manual","요청에 실패하면 오류를 냅니다.","method · 메서드 이름 / args · 인자 표","hc.request(method, args)","hc.request",""},
        {"hc.sleep","ms","nil","manual","지정한 시간 동안 기다립니다.","ms · 0에서 1000 사이의 밀리초","hc.sleep(ms)","hc.sleep",""},
        {"hc.job.await","handle","any","manual","작업이 끝날 때까지 기다립니다.","handle · 이 실행에서 받은 핸들","hc.job.await(handle)","hc.job.await",""},
        {"hc.job.poll","handle","table","manual","작업 진행 상황을 확인합니다.","handle · 이 실행에서 받은 핸들","hc.job.poll(handle)","hc.job.poll",""},
        {"hc.job.cancel","handle","boolean","manual","작업 취소를 요청합니다.","handle · 이 실행에서 받은 핸들","hc.job.cancel(handle)","hc.job.cancel",""},
        {"hc.job.snapshot","handle","table","manual","작업 상태를 읽습니다.","handle · 이 실행에서 받은 핸들","hc.job.snapshot(handle)","hc.job.snapshot",""},
        {"hc.workspace.snapshot","","table","manual","작업 공간 상태를 읽습니다.","인수 없음","hc.workspace.snapshot()","hc.workspace.snapshot",""},
        {"hc.viewer.open","resource","string","manual","선택한 항목의 뷰어를 엽니다.","resource · 선택 항목 핸들","hc.viewer.open(resource)","hc.viewer.open",""},
        {"hc.viewer.snapshot","handle","table","manual","뷰어 상태를 읽습니다.","handle · 이 실행에서 받은 핸들","hc.viewer.snapshot(handle)","hc.viewer.snapshot",""},
        {"hc.viewer.execute","handle, command","boolean","manual","뷰어 명령을 실행합니다.","handle · 뷰어 핸들 / command · 명령","hc.viewer.execute(handle, command)","hc.viewer.execute",""},
        {"hc.viewer.close","handle","boolean","manual","뷰어를 닫습니다.","handle · 이 실행에서 받은 핸들","hc.viewer.close(handle)","hc.viewer.close",""},
        {"hc.events.subscribe","event","string","manual","이벤트를 구독합니다.","event · 이벤트 이름","hc.events.subscribe(event)","hc.events.subscribe",""},
        {"hc.events.poll","handle","table","manual","구독한 이벤트를 가져옵니다.","handle · 이 실행에서 받은 핸들","hc.events.poll(handle)","hc.events.poll",""},
        {"hc.events.unsubscribe","handle","boolean","manual","이벤트 구독을 해제합니다.","handle · 이 실행에서 받은 핸들","hc.events.unsubscribe(handle)","hc.events.unsubscribe",""},
        {"hc.fs.resource","handle","table","manual","선택한 항목의 공급자와 키를 읽습니다.","handle · 이 실행에서 받은 핸들","hc.fs.resource(handle)","hc.fs.resource",""},
        {"hc.selection.snapshot","","table","manual","현재 선택을 읽습니다.","인수 없음","hc.selection.snapshot()","hc.selection.snapshot",""},
        {"hc.commands.invoke","context, command, parameters?","string","manual","명령을 실행합니다.","context · 탭 핸들 / command · 명령 ID / parameters · 인자 표","hc.commands.invoke(context, command, parameters)","hc.commands.invoke",""},
        {"hc.fs.move","context, parameters?","string","manual","파일 이동 명령을 바로 실행합니다.","context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.","hc.fs.move(context, parameters)","hc.fs.move",""},
        {"hc.fs.copy","context, parameters?","string","manual","파일 복사 명령을 바로 실행합니다.","context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.","hc.fs.copy(context, parameters)","hc.fs.copy",""},
        {"hc.fs.rename","context, parameters?","string","manual","파일 이름 변경 명령을 바로 실행합니다.","context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.","hc.fs.rename(context, parameters)","hc.fs.rename",""},
        {"hc.fs.mkdir","context, parameters?","string","manual","파일 폴더 생성 명령을 바로 실행합니다.","context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.","hc.fs.mkdir(context, parameters)","hc.fs.mkdir",""},
        {"hc.fs.delete","context, parameters?","string","manual","파일 삭제 명령을 바로 실행합니다.","context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.","hc.fs.delete(context, parameters)","hc.fs.delete",""},
    };

    // Build a fresh public table, keeping the implementation closures private.
    inline std::string Bindings(bool Rule, std::span<const ApiEntry> Entries=Catalog)
    {
        std::string Code = R"lua(
local private, public = hc, {args={source="source"}}
local planMethods, wdxMethods = {}, {}
local function expose(dst, name, fn)
    local ns, member = name:match("^hc%.([%w_]+)%.([%w_]+)$")
    if ns then
        dst[ns]=dst[ns] or {}
        dst[ns][member]=fn
    else dst[name:sub(4)]=fn end
end
local function methods(obj, names)
    local result = {run=obj.run}
    for name,impl in pairs(names) do result[name]=assert(obj[impl]) end
    return result
end
)lua";
        for (const auto& Api : Entries) {
            if (!Api.Allowed(Rule)) continue;
            const auto Name=std::string(Api.name_), Impl=std::string(Api.implementation_);
            if (const auto Pos=Impl.find(':'); Pos!=std::string::npos) {
                Code+=Impl.substr(0,Pos)+"Methods['"+Name.substr(Name.find(':')+1)+"']='"+Impl.substr(Pos+1)+"'\n";
                continue;
            }
            auto Function="private."+Impl.substr(3);
            if (Impl=="hc.plan.new") Function="function(...) return methods("+Function+"(...),planMethods) end";
            if (Impl=="hc.wdx") Function="function(...) return methods("+Function+"(...),wdxMethods) end";
            Code+="expose(public,'"+Name+"',assert("+Function+"))\n";
        }
        if (!Rule) Code+="public.apiVersion=private.apiVersion public.null=private.null public.jobs=public.job\n";
        return Code+"hc=public\n";
    }
}

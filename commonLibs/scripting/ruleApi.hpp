#pragma once

/// 모듈
#include "scriptCatalog.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <string_view>

namespace hc::script
{
    enum class ScriptMode { Manual, Rule };

    constexpr bool RuleMethod(std::string_view Name, ScriptMode Mode)
    {
        if (Name.empty()) return false;
        for (const auto& Api : Catalog) {
            if (!Api.Allowed(Mode==ScriptMode::Rule)) continue;
            auto Methods = Api.methods_;
            while (!Methods.empty()) {
                const auto End = Methods.find(',');
                if (Methods.substr(0,End)==Name) return true;
                if (End==std::string_view::npos) break;
                Methods.remove_prefix(End+1);
            }
        }
        return false;
    }

    // The VM receives closures over request, never the unrestricted gateway in rule mode.
    inline constexpr auto RuleBindings = R"lua(
local request, rule = hc.request, hc._rule
hc._rule = nil
if rule then hc = {fs={},args={source="source"}} end
local function handle(f) if type(f)=="table" then return f.handle end return f end
hc.meta = {}
function hc.meta.read(f) return request("meta.read",{handle=handle(f)}) end
function hc.meta.raw(f) return request("meta.raw",{handle=handle(f)}) end
function hc.meta.readMany(items,cursor)
    local ids={}
    for i,f in ipairs(items) do ids[i]=handle(f) end
    return request("meta.readMany",{items=ids,cursor=cursor})
end
function hc.fs.walk(root,opt)
    local cursor=request("fs.walk.open",{root=root,opt=opt or {}})
    local page,i,seq={},0,0
    return function()
        if i==#page then
            if not cursor then return nil end
            seq=seq+1
            local reply=request("fs.walk.next",{cursor=cursor,seq=seq})
            page,i,cursor=reply.items,0,reply.next
        end
        i=i+1
        return page[i]
    end
end
function hc.fs.companions(f) return request("fs.companions",{handle=handle(f)}) end
function hc.wdx(name)
    return {get=function(_,f,field) return request("wdx.get",{name=name,field=field,handle=handle(f)}) end}
end
hc.path={}
function hc.path.sanitize(value) return request("path.sanitize",{text=tostring(value)}) end
function hc.path.join(...) return (table.concat({...},"/"):gsub("\\","/"):gsub("/+","/")) end
function hc.path.splitExt(path)
    local stem,ext=path:match("^(.+)%.([^./\\]+)$")
    return stem or path,ext or ""
end
local sanitize = hc.path.sanitize
function hc.path.expand(pattern,values)
    return (pattern:gsub("{([%w_%.]+):?(0*)}",function(key,zeros)
        local value=values[key]
        if value==nil then return "" end
        if type(value)=="table" then value=table.concat(value,", ") end
        if #zeros>0 and #zeros<=16 and math.tointeger(value) then value=string.format("%0"..#zeros.."d",value) end
        return sanitize(value)
    end))
end
function hc.log(text) return request("log",{text=tostring(text)}) end
if rule then
    hc.plan={}
    function hc.plan.new(opt)
        local run=request("plan.new",opt or {})
        local buffer,seq={},0
        local plan={run=run}
        local function flush()
            if #buffer>0 then
                seq=seq+1
                request("plan.append",{run=run,seq=seq,items=buffer})
                buffer={}
            end
        end
        for _,action in ipairs({"move","copy","rename","setTags","skip","note"}) do
            plan[action]=function(self,f,dest,options)
                if action=="note" and dest==nil then dest,f=f,nil end
                buffer[#buffer+1]={action=action,handle=handle(f),value=dest,opt=options,rule=self.rule}
                if #buffer>=32 or action=="setTags" then flush() end
                return self
            end
        end
        function plan:append(batch)
            flush()
            local ok=request("plan.append",batch)
            seq=batch.seq
            return ok
        end
        function plan:commit()
            flush()
            return request("plan.commit",{run=run,seq=seq})
        end
        return plan
    end
end
)lua";
}

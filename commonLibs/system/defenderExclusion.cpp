#include "defenderExclusion.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <Wbemidl.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>

namespace hc::system {
namespace {
using Microsoft::WRL::ComPtr;

// 이 함수들은 작업 스레드에서 부른다. 이미 다른 아파트먼트로 초기화된 스레드(RPC_E_CHANGED_MODE)면 그대로 쓴다.
struct ComScope
{
    HRESULT result = CoInitializeEx( nullptr, COINIT_MULTITHREADED );
    ~ComScope() { if( SUCCEEDED( result ) ) CoUninitialize(); }
    bool Ok() const { return SUCCEEDED( result ) || result == RPC_E_CHANGED_MODE; }
};

struct Bstr
{
    BSTR value;
    explicit Bstr( const wchar_t* Text ) : value( SysAllocString( Text ) ) {}
    ~Bstr() { SysFreeString( value ); }
    Bstr( const Bstr& ) = delete;
    Bstr& operator=( const Bstr& ) = delete;
    operator BSTR() const { return value; }
};

struct Variant
{
    VARIANT value;
    Variant() { VariantInit( &value ); }
    ~Variant() { VariantClear( &value ); }
    Variant( const Variant& ) = delete;
    Variant& operator=( const Variant& ) = delete;
};

HRESULT Connect( ComPtr<IWbemServices>& Services )
{
    ComPtr<IWbemLocator> Locator;
    auto Result = CoCreateInstance( CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &Locator ) );
    if( FAILED( Result ) ) return Result;
    Result = Locator->ConnectServer( Bstr( L"ROOT\\Microsoft\\Windows\\Defender" ), nullptr, nullptr, nullptr,
                                     WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &Services );
    if( FAILED( Result ) ) return Result;
    return CoSetProxyBlanket( Services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                              RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE );
}

ComPtr<IWbemClassObject> FirstRow( IWbemServices* Services, const wchar_t* Query, HRESULT& Result )
{
    ComPtr<IEnumWbemClassObject> Rows;
    Result = Services->ExecQuery( Bstr( L"WQL" ), Bstr( Query ), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &Rows );
    if( FAILED( Result ) ) return {};
    ComPtr<IWbemClassObject> Row;
    ULONG Count = 0;
    Result = Rows->Next( 15000, 1, &Row, &Count );
    if( SUCCEEDED( Result ) && !Count ) Result = WBEM_E_NOT_FOUND;
    return SUCCEEDED( Result ) ? Row : ComPtr<IWbemClassObject>{};
}

bool BoolOf( IWbemClassObject* Row, const wchar_t* Name )
{
    Variant Value;
    return SUCCEEDED( Row->Get( Name, 0, &Value.value, nullptr, nullptr ) ) && Value.value.vt == VT_BOOL && Value.value.boolVal != VARIANT_FALSE;
}

std::wstring Normalized( std::wstring Path )
{
    std::replace( Path.begin(), Path.end(), L'/', L'\\' );
    std::transform( Path.begin(), Path.end(), Path.begin(), []( wchar_t C ) { return wchar_t( std::towlower( C ) ); } );
    return Path;
}
} // namespace

DefenderStatus QueryDefenderStatus()
{
    ComScope Com;
    if( !Com.Ok() ) return { DefenderAvailability::Unknown, {}, uint32_t( Com.result ) };
    ComPtr<IWbemServices> Services;
    auto Result = Connect( Services );
    if( Result == WBEM_E_INVALID_NAMESPACE ) return { DefenderAvailability::Absent, {}, 0 };
    if( FAILED( Result ) ) return { DefenderAvailability::Unknown, {}, uint32_t( Result ) };
    const auto Row = FirstRow( Services.Get(), L"SELECT AMServiceEnabled, AntivirusEnabled, AMRunningMode FROM MSFT_MpComputerStatus", Result );
    if( !Row ) return { Result == WBEM_E_INVALID_CLASS || Result == WBEM_E_NOT_FOUND ? DefenderAvailability::Absent : DefenderAvailability::Unknown,
                        {}, uint32_t( Result ) };
    DefenderStatus Status;
    Variant Mode;
    if( SUCCEEDED( Row->Get( L"AMRunningMode", 0, &Mode.value, nullptr, nullptr ) ) && Mode.value.vt == VT_BSTR && Mode.value.bstrVal )
        Status.mode = Mode.value.bstrVal;
    // 다른 백신이 등록되면 Defender는 수동(Passive) 모드가 되어 실시간 검사를 하지 않는다. 그때는 예외를 넣어도 효과가 없다.
    const bool Normal = Status.mode.empty() || _wcsicmp( Status.mode.c_str(), L"Normal" ) == 0;
    const bool On = BoolOf( Row.Get(), L"AMServiceEnabled" ) && BoolOf( Row.Get(), L"AntivirusEnabled" );
    Status.availability = On && Normal ? DefenderAvailability::Active : DefenderAvailability::Passive;
    return Status;
}

std::optional<bool> DefenderProcessExcluded( const std::wstring& Image, uint32_t* Error )
{
    const auto Fail = [&]( HRESULT Code ) -> std::optional<bool> { if( Error ) *Error = uint32_t( Code ); return std::nullopt; };
    ComScope Com;
    if( !Com.Ok() ) return Fail( Com.result );
    ComPtr<IWbemServices> Services;
    auto Result = Connect( Services );
    if( FAILED( Result ) ) return Fail( Result );
    const auto Row = FirstRow( Services.Get(), L"SELECT ExclusionProcess FROM MSFT_MpPreference", Result );
    if( !Row ) return Fail( Result );
    Variant List;
    if( FAILED( Result = Row->Get( L"ExclusionProcess", 0, &List.value, nullptr, nullptr ) ) ) return Fail( Result );
    if( List.value.vt == VT_NULL || List.value.vt == VT_EMPTY ) return false;
    if( List.value.vt != ( VT_ARRAY | VT_BSTR ) || !List.value.parray ) return Fail( E_UNEXPECTED );
    LONG Lower = 0, Upper = -1;
    SafeArrayGetLBound( List.value.parray, 1, &Lower );
    SafeArrayGetUBound( List.value.parray, 1, &Upper );
    const auto Target = Normalized( Image );
    for( LONG I = Lower; I <= Upper; ++I ) {
        BSTR Item = nullptr;
        if( FAILED( SafeArrayGetElement( List.value.parray, &I, &Item ) ) ) continue;
        const std::wstring Text = Item ? Item : L"";
        SysFreeString( Item );
        // 일반 권한에서는 목록 대신 안내 문구 하나가 온다.
        if( Text.rfind( L"N/A", 0 ) == 0 ) return Fail( E_ACCESSDENIED );
        if( Normalized( Text ) == Target ) return true;
    }
    return false;
}

uint32_t SetDefenderProcessExclusion( const std::wstring& Image, bool Add )
{
    ComScope Com;
    if( !Com.Ok() ) return uint32_t( Com.result );
    ComPtr<IWbemServices> Services;
    auto Result = Connect( Services );
    if( FAILED( Result ) ) return uint32_t( Result );
    const auto Method = Add ? L"Add" : L"Remove";
    ComPtr<IWbemClassObject> Class, Signature, Input, Output;
    if( FAILED( Result = Services->GetObject( Bstr( L"MSFT_MpPreference" ), 0, nullptr, &Class, nullptr ) ) ) return uint32_t( Result );
    if( FAILED( Result = Class->GetMethod( Method, 0, &Signature, nullptr ) ) || !Signature ) return uint32_t( FAILED( Result ) ? Result : E_UNEXPECTED );
    if( FAILED( Result = Signature->SpawnInstance( 0, &Input ) ) ) return uint32_t( Result );
    Variant Value;
    Value.value.vt = VT_ARRAY | VT_BSTR;
    Value.value.parray = SafeArrayCreateVector( VT_BSTR, 0, 1 );
    if( !Value.value.parray ) return uint32_t( E_OUTOFMEMORY );
    LONG Index = 0;
    {
        Bstr Path( Image.c_str() );
        if( FAILED( Result = SafeArrayPutElement( Value.value.parray, &Index, Path.value ) ) ) return uint32_t( Result );
    }
    if( FAILED( Result = Input->Put( L"ExclusionProcess", 0, &Value.value, 0 ) ) ) return uint32_t( Result );
    if( FAILED( Result = Services->ExecMethod( Bstr( L"MSFT_MpPreference" ), Bstr( Method ), 0, nullptr, Input.Get(), &Output, nullptr ) ) )
        return uint32_t( Result );
    Variant Returned;
    if( Output && SUCCEEDED( Output->Get( L"ReturnValue", 0, &Returned.value, nullptr, nullptr ) ) ) {
        if( Returned.value.vt == VT_I4 && Returned.value.lVal ) return uint32_t( Returned.value.lVal );
        if( Returned.value.vt == VT_UI4 && Returned.value.ulVal ) return Returned.value.ulVal;
    }
    return 0;
}

} // namespace hc::system

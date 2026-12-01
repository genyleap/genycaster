/*!
 * @file        ui/app/platform/push/windows_session_acl.hpp
 * @brief       Windows private session storage boundary.
 *
 * @details
 * Validates and restricts filesystem ownership and access to the current user.
 *
 * @author      Genyleap contributors
 * @since       01 Dec 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#pragma once
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <memory>
#include <vector>

namespace genycaster::push::session::win {
struct LocalRelease { void operator()(void* p) const noexcept { if(p)LocalFree(p); } };
using LocalMemory=std::unique_ptr<void,LocalRelease>;
struct HandleRelease { void operator()(void* p) const noexcept { if(p)CloseHandle(p); } };
inline std::vector<BYTE> userSid()
{
    HANDLE raw{};
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw))return {};
    std::unique_ptr<void,HandleRelease> token(raw);
    DWORD size{};
    GetTokenInformation(raw,TokenUser,nullptr,0,&size);
    if(!size||size>65536)return {};
    std::vector<BYTE> buffer(size);
    if(!GetTokenInformation(raw,TokenUser,buffer.data(),size,&size))return {};
    auto* sid=reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;
    if(!IsValidSid(sid))return {};
    std::vector<BYTE> result(GetLengthSid(sid));
    if(!CopySid(static_cast<DWORD>(result.size()),result.data(),sid))return {};
    return result;
}
inline bool owned(const QString& path,bool directory)
{
    auto native=QDir::toNativeSeparators(path).toStdWString();
    const DWORD attrs=GetFileAttributesW(native.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES||(attrs&FILE_ATTRIBUTE_REPARSE_POINT)||
       bool(attrs&FILE_ATTRIBUTE_DIRECTORY)!=directory)return false;
    auto user=userSid();if(user.empty())return false;
    PSID owner{};PACL acl{};PSECURITY_DESCRIPTOR raw{};
    const DWORD error=GetNamedSecurityInfoW(native.data(),SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&raw);
    LocalMemory descriptor(raw);
    if(error!=ERROR_SUCCESS||!owner||!acl||!EqualSid(owner,user.data()))return false;
    bool userAccess=false;
    for(DWORD i=0;i<acl->AceCount;++i){
        void* item{};
        if(!GetAce(acl,i,&item))return false;
        const auto* header=static_cast<const ACE_HEADER*>(item);
        if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)return false;
        auto* allow=static_cast<ACCESS_ALLOWED_ACE*>(item);
        PSID sid=&allow->SidStart;
        if(!IsValidSid(sid))return false;
        if(EqualSid(sid,user.data()))userAccess=true;
        else if(!IsWellKnownSid(sid,WinLocalSystemSid))return false;
    }
    return userAccess;
}
inline bool create(const QString& path)
{
    auto sid=userSid();if(sid.empty())return false;
    LPWSTR text{};
    if(!ConvertSidToStringSidW(sid.data(),&text))return false;
    LocalMemory string(text);
    const std::wstring user(text);
    const auto rule=L"O:"+user+L"D:P(A;OICI;FA;;;"+user+L")(A;OICI;FA;;;SY)";
    PSECURITY_DESCRIPTOR raw{};
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(rule.c_str(),SDDL_REVISION_1,&raw,nullptr))return false;
    LocalMemory descriptor(raw);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES),raw,FALSE};
    const auto native=QDir::toNativeSeparators(path).toStdWString();
    return CreateDirectoryW(native.c_str(),&attributes)||GetLastError()==ERROR_ALREADY_EXISTS;
}
}

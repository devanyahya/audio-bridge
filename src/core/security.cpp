// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/security.h"

#include <sddl.h>

#include <cstddef>
#include <string>
#include <vector>

namespace core {

OnlyThisUser::~OnlyThisUser() {
    if (descriptor_) LocalFree(descriptor_);
}

bool OnlyThisUser::make() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    std::vector<std::max_align_t> room(bytes / sizeof(std::max_align_t) + 1);
    const bool known = bytes > 0 && GetTokenInformation(token, TokenUser, room.data(), bytes, &bytes);
    const DWORD error = GetLastError();
    CloseHandle(token);
    if (!known) {
        SetLastError(error);
        return false;
    }
    wchar_t* sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(room.data())->User.Sid, &sid)) return false;

    // Each part is written out, because Windows would fill in others for a program that runs
    // as administrator: the Administrators group as owner, and its own list of who may.
    // O:   the owner is the user.
    // D:P  the list of who may. It is protected, so nothing is inherited, and it has one
    //      entry: everything for this user.
    // S:   the integrity label "medium", so that the user's ordinary programs may write.
    const std::wstring user = sid;
    const std::wstring text = L"O:" + user + L"D:P(A;;GA;;;" + user + L")S:(ML;;NW;;;ME)";
    LocalFree(sid);

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text.c_str(), SDDL_REVISION_1, &descriptor,
                                                              nullptr)) {
        return false;
    }
    if (descriptor_) LocalFree(descriptor_);
    descriptor_ = descriptor;
    attributes_.nLength = sizeof attributes_;
    attributes_.lpSecurityDescriptor = descriptor_;
    attributes_.bInheritHandle = FALSE;
    return true;
}

}  // namespace core

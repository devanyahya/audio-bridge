// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "common/combase.h"

#include <new>

extern CFactoryTemplate g_Templates[];
extern int g_cTemplates;

static LONG objects = 0;

CUnknown::CUnknown(const char*, IUnknown* outer, HRESULT*)
    : identity_(*this), outer_(outer ? outer : &identity_) {}

HRESULT STDMETHODCALLTYPE CUnknown::NonDelegatingQueryInterface(REFIID id, void** result) {
    if (!result) return E_POINTER;
    *result = nullptr;
    return IsEqualIID(id, IID_IUnknown) ? GetInterface(&identity_, result) : E_NOINTERFACE;
}

ULONG CUnknown::NonDelegatingAddRef() {
    InterlockedIncrement(&objects);
    return static_cast<ULONG>(InterlockedIncrement(&count_));
}

ULONG CUnknown::NonDelegatingRelease() {
    InterlockedDecrement(&objects);
    const LONG left = InterlockedDecrement(&count_);
    if (left == 0) delete this;
    return static_cast<ULONG>(left);
}

HRESULT CUnknown::GetInterface(IUnknown* which, void** result) {
    if (!result) return E_POINTER;
    which->AddRef();
    *result = which;
    return S_OK;
}

namespace {

class Factory final : public IClassFactory {
public:
    explicit Factory(const CFactoryTemplate& what) : what_(what) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (!IsEqualIID(id, IID_IUnknown) && !IsEqualIID(id, IID_IClassFactory)) return E_NOINTERFACE;
        AddRef();
        *result = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&count_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&count_);
        if (left == 0) delete this;
        return static_cast<ULONG>(left);
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID id, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (outer && !IsEqualIID(id, IID_IUnknown)) return CLASS_E_NOAGGREGATION;
        HRESULT made = S_OK;
        CUnknown* object = what_.create(outer, &made);
        if (!object) return E_OUTOFMEMORY;
        // Held for the question, so that it goes away by itself when the answer is no.
        object->NonDelegatingAddRef();
        if (SUCCEEDED(made)) made = object->NonDelegatingQueryInterface(id, result);
        object->NonDelegatingRelease();
        return made;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        lock ? InterlockedIncrement(&objects) : InterlockedDecrement(&objects);
        return S_OK;
    }

private:
    const CFactoryTemplate& what_;
    LONG count_ = 1;
};

}  // namespace

STDAPI DllGetClassObject(REFCLSID id, REFIID interfaceId, void** result) {
    if (!result) return E_POINTER;
    *result = nullptr;
    for (int i = 0; i < g_cTemplates; ++i) {
        if (!IsEqualCLSID(*g_Templates[i].id, id)) continue;
        auto* factory = new (std::nothrow) Factory(g_Templates[i]);
        if (!factory) return E_OUTOFMEMORY;
        const HRESULT got = factory->QueryInterface(interfaceId, result);
        factory->Release();
        return got;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow() { return objects == 0 ? S_OK : S_FALSE; }

// The sample can register itself. This build of it cannot: the tests change nothing in the registry
// that others see.
LONG RegisterAsioDriver(CLSID, char*, char*, char*, char*) { return ERROR_NOT_SUPPORTED; }
LONG UnregisterAsioDriver(CLSID, char*, char*) { return ERROR_NOT_SUPPORTED; }

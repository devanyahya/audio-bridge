// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The few COM helpers the ASIO SDK's sample driver asks for under this name, written anew
// and only as large as it needs them.

#pragma once

#include <windows.h>
#include <objbase.h>

// The identity of an object. The object itself answers through the NonDelegating functions;
// all its interfaces pass their calls to the identity, or to the object around it.
class CUnknown {
public:
    CUnknown(const char* name, IUnknown* outer, HRESULT* result);
    virtual ~CUnknown() = default;
    CUnknown(const CUnknown&) = delete;
    CUnknown& operator=(const CUnknown&) = delete;

    IUnknown* GetOwner() const { return outer_; }

    virtual HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(REFIID id, void** result);
    ULONG NonDelegatingAddRef();
    ULONG NonDelegatingRelease();

protected:
    HRESULT GetInterface(IUnknown* which, void** result);

private:
    class Identity final : public IUnknown {
    public:
        explicit Identity(CUnknown& object) : object_(object) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override {
            return object_.NonDelegatingQueryInterface(id, result);
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return object_.NonDelegatingAddRef(); }
        ULONG STDMETHODCALLTYPE Release() override { return object_.NonDelegatingRelease(); }

    private:
        CUnknown& object_;
    };

    Identity identity_;
    IUnknown* outer_;
    LONG count_ = 0;
};

#define DECLARE_IUNKNOWN                                                              \
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override {     \
        return GetOwner()->QueryInterface(id, result);                                \
    }                                                                                 \
    ULONG STDMETHODCALLTYPE AddRef() override { return GetOwner()->AddRef(); }        \
    ULONG STDMETHODCALLTYPE Release() override { return GetOwner()->Release(); }

// One line for each class in the DLL.
struct CFactoryTemplate {
    const wchar_t* name;
    const CLSID* id;
    CUnknown* (*create)(IUnknown* outer, HRESULT* result);
};

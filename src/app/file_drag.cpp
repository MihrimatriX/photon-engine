// file_drag.cpp — OLE IDropTarget: yolları okur, konumu pencere pikseline çevirir, sürüklenen simgeyi sistemin
// kendi yardımcısına (IDropTargetHelper) çizdirir.
#include "app/file_drag.h"

#include <GLFW/glfw3.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include "core/platform/path.h"

#include <utility>

namespace photon {

#ifdef _WIN32

namespace {

using Microsoft::WRL::ComPtr;

std::vector<std::string> filePaths(IDataObject* data) {
    std::vector<std::string> out;
    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (!data || FAILED(data->GetData(&fmt, &medium))) return out;
    if (const auto drop = static_cast<HDROP>(GlobalLock(medium.hGlobal))) {
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            std::wstring w(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
            w.resize(DragQueryFileW(drop, i, w.data(), static_cast<UINT>(w.size())));
            out.push_back(pathToUtf8(std::filesystem::path(w)));
        }
        GlobalUnlock(medium.hGlobal);
    }
    ReleaseStgMedium(&medium);
    return out;
}

class Target final : public IDropTarget {
public:
    Target(HWND window, FileDrag::Events events) : m_window(window), m_events(std::move(events)) {
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_helper)); // olmazsa yalnız simge görünmez
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = iid == IID_IUnknown || iid == IID_IDropTarget ? static_cast<IDropTarget*>(this) : nullptr;
        if (!*out) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&m_refs);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL at, DWORD* effect) override {
        m_paths = filePaths(data);
        *effect = m_paths.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        POINT p{at.x, at.y};
        if (m_helper) m_helper->DragEnter(m_window, data, &p, *effect);
        report(m_events.over, at);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL at, DWORD* effect) override {
        *effect = m_paths.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        POINT p{at.x, at.y};
        if (m_helper) m_helper->DragOver(&p, *effect);
        report(m_events.over, at);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (m_helper) m_helper->DragLeave();
        m_paths.clear();
        if (m_events.leave) m_events.leave();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL at, DWORD* effect) override {
        *effect = m_paths.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        POINT p{at.x, at.y};
        if (m_helper) m_helper->Drop(data, &p, *effect);
        report(m_events.drop, at);
        m_paths.clear();
        if (m_events.leave) m_events.leave();
        return S_OK;
    }

private:
    ~Target() = default;
    void report(const std::function<void(const std::vector<std::string>&, float, float)>& f, POINTL at) const {
        if (m_paths.empty() || !f) return;
        POINT p{at.x, at.y};
        ScreenToClient(m_window, &p);
        f(m_paths, static_cast<float>(p.x), static_cast<float>(p.y));
    }

    LONG m_refs = 1;
    HWND m_window;
    FileDrag::Events m_events;
    ComPtr<IDropTargetHelper> m_helper;
    std::vector<std::string> m_paths;
};

} // namespace

bool FileDrag::attach(GLFWwindow* window, Events events) {
    if (m_target || IsUserAnAdmin()) return false;
    if (FAILED(OleInitialize(nullptr))) return false;
    HWND h = glfwGetWin32Window(window);
    auto* target = new Target(h, std::move(events));
    if (FAILED(RegisterDragDrop(h, target))) {
        target->Release();
        OleUninitialize();
        return false;
    }
    m_window = window;
    m_target = target;
    return true;
}

void FileDrag::detach() {
    if (!m_target) return;
    RevokeDragDrop(glfwGetWin32Window(m_window));
    static_cast<Target*>(m_target)->Release();
    m_target = nullptr;
    OleUninitialize();
}

bool FileDrag::simulate(GLFWwindow* window, const std::vector<std::string>& paths, float x, float y, bool drop) {
    HWND h = glfwGetWin32Window(window);
    auto* target = static_cast<IDropTarget*>(GetPropW(h, L"OleDropTargetInterface"));
    if (!target) return false;
    std::vector<PIDLIST_ABSOLUTE> ids;
    for (const std::string& p : paths)
        if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(pathFromUtf8(p).make_preferred().c_str())) ids.push_back(id);
    ComPtr<IShellItemArray> items;
    ComPtr<IDataObject> data;
    const bool ok = ids.size() == paths.size() && SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()), const_cast<PCIDLIST_ABSOLUTE_ARRAY>(ids.data()), &items)) &&
                    SUCCEEDED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))) && filePaths(data.Get()).size() == paths.size();
    for (PIDLIST_ABSOLUTE id : ids) ILFree(id);
    if (!ok) return false;
    POINT p{static_cast<LONG>(x), static_cast<LONG>(y)};
    ClientToScreen(h, &p);
    const POINTL at{p.x, p.y};
    DWORD effect = DROPEFFECT_COPY;
    target->DragEnter(data.Get(), MK_LBUTTON, at, &effect);
    effect = DROPEFFECT_COPY;
    target->DragOver(MK_LBUTTON, at, &effect);
    if (drop) target->Drop(data.Get(), 0, at, &effect);
    return effect == DROPEFFECT_COPY;
}

#else

bool FileDrag::attach(GLFWwindow*, Events) { return false; }
void FileDrag::detach() {}
bool FileDrag::simulate(GLFWwindow*, const std::vector<std::string>&, float, float, bool) { return false; }

#endif

} // namespace photon

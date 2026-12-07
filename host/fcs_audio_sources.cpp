#include "fcs_audio.hpp"
#include "fcs_com.hpp"
#include "fcs_audio_route_policy.hpp"

#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <tlhelp32.h>
#include <wchar.h>

namespace fcs::host {
namespace {

class AudioComScope final {
public:
    AudioComScope() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~AudioComScope() { if (SUCCEEDED(result_)) CoUninitialize(); }
    HRESULT Result() const { return result_ == RPC_E_CHANGED_MODE ? S_OK : result_; }
private:
    HRESULT result_;
};

ULONGLONG FileTimeValue(const FILETIME& value) {
    return (static_cast<ULONGLONG>(value.dwHighDateTime) << 32) |
           value.dwLowDateTime;
}

bool ProcessInfo(DWORD pid, AudioProcess& identity, wchar_t* path, DWORD chars) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                                  FALSE, pid);
    if (!process) return false;
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool live = WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
        GetProcessTimes(process, &created, &exited, &kernel, &user) &&
        (!path || QueryFullProcessImageNameW(process, 0, path, &chars));
    CloseHandle(process);
    if (live) identity = AudioProcess{pid, FileTimeValue(created)};
    return live;
}

const wchar_t* FileName(const wchar_t* path) {
    const wchar_t* slash = wcsrchr(path, L'\\');
    return slash ? slash + 1 : path;
}

DWORD ParentProcess(HANDLE snapshot, DWORD pid) {
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == pid) return entry.th32ParentProcessID;
        } while (Process32NextW(snapshot, &entry));
    }
    return 0;
}

void AddAudioApp(AudioAppList& apps, HANDLE snapshot, DWORD pid) {
    if (!pid || pid == GetCurrentProcessId()) return;
    AudioProcess process{};
    wchar_t path[MAX_PATH]{};
    if (!ProcessInfo(pid, process, path, _countof(path))) return;
    wchar_t ownImage[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, ownImage, _countof(ownImage)) &&
        _wcsicmp(ownImage, path) == 0) return;
    if (_wcsicmp(FileName(path), L"ffxiv_dx11.exe") == 0) return;
    // Chromium-based apps often render from a child process. Capture their
    // same-executable root once, including its audio children, rather than
    // showing several indistinguishable Spotify/browser entries.
    for (UINT depth = 0; depth < 32; ++depth) {
        const DWORD parent = ParentProcess(snapshot, process.pid);
        if (!parent || parent == process.pid) break;
        AudioProcess candidate{};
        wchar_t parentPath[MAX_PATH]{};
        if (!ProcessInfo(parent, candidate, parentPath, _countof(parentPath)) ||
            candidate.creationTime > process.creationTime ||
            _wcsicmp(path, parentPath) != 0) break;
        process = candidate;
    }
    if (process.pid == GetCurrentProcessId()) return;
    for (UINT index = 1; index < apps.count; ++index) {
        if (apps.items[index].process.pid == process.pid &&
            apps.items[index].process.creationTime == process.creationTime) return;
    }
    if (apps.count >= kMaxAudioApps) return;
    auto& source = apps.items[apps.count++];
    source.process = process;
    wcsncpy_s(source.imagePath, path, _TRUNCATE);
    wchar_t executable[MAX_PATH]{};
    wcsncpy_s(executable, FileName(path), _TRUNCATE);
    wchar_t* extension = wcsrchr(executable, L'.');
    if (extension && _wcsicmp(extension, L".exe") == 0) *extension = L'\0';
    _snwprintf_s(source.name, _countof(source.name), _TRUNCATE,
                 L"%s (PID %lu)", executable, process.pid);
}

HRESULT MakeEnumerator(IMMDeviceEnumerator** enumerator) {
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator));
}

} // namespace

bool ReadAudioProcessIdentity(DWORD pid, AudioProcess& process) {
    return pid && ProcessInfo(pid, process, nullptr, 0);
}

HRESULT EnumerateAudioApps(AudioAppList& apps) {
    apps = AudioAppList{};
    apps.count = 1;
    apps.items[0].game = true;
    apps.items[0].selected = true;
    wcsncpy_s(apps.items[0].name, L"FFXIV (game)", _TRUNCATE);
    AudioComScope com;
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDeviceCollection* endpoints = nullptr;
    HRESULT hr = com.Result();
    if (SUCCEEDED(hr)) hr = MakeEnumerator(&enumerator);
    if (SUCCEEDED(hr)) hr = enumerator->EnumAudioEndpoints(
        eRender, DEVICE_STATE_ACTIVE, &endpoints);
    UINT count = 0;
    if (SUCCEEDED(hr)) hr = endpoints->GetCount(&count);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    for (UINT index = 0; SUCCEEDED(hr) && index < count; ++index) {
        IMMDevice* endpoint = nullptr;
        IAudioSessionManager2* manager = nullptr;
        IAudioSessionEnumerator* sessions = nullptr;
        HRESULT item = endpoints->Item(index, &endpoint);
        if (SUCCEEDED(item)) item = endpoint->Activate(
            __uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(&manager));
        if (SUCCEEDED(item)) item = manager->GetSessionEnumerator(&sessions);
        int sessionCount = 0;
        if (SUCCEEDED(item)) item = sessions->GetCount(&sessionCount);
        for (int slot = 0; SUCCEEDED(item) && slot < sessionCount; ++slot) {
            IAudioSessionControl* session = nullptr;
            IAudioSessionControl2* details = nullptr;
            HRESULT sessionResult = sessions->GetSession(slot, &session);
            if (SUCCEEDED(sessionResult)) sessionResult = session->QueryInterface(
                __uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&details));
            AudioSessionState state = AudioSessionStateExpired;
            DWORD pid = 0;
            if (SUCCEEDED(sessionResult) &&
                SUCCEEDED(details->GetState(&state)) && state != AudioSessionStateExpired &&
                details->IsSystemSoundsSession() != S_OK &&
                SUCCEEDED(details->GetProcessId(&pid))) AddAudioApp(apps, snapshot, pid);
            ReleaseCom(details);
            ReleaseCom(session);
        }
        ReleaseCom(sessions);
        ReleaseCom(manager);
        ReleaseCom(endpoint);
    }
    if (snapshot != INVALID_HANDLE_VALUE) CloseHandle(snapshot);
    ReleaseCom(endpoints);
    ReleaseCom(enumerator);
    for (UINT index = 2; index < apps.count; ++index) {
        const AudioAppSource item = apps.items[index];
        UINT position = index;
        while (position > 1 && _wcsicmp(apps.items[position - 1].name, item.name) > 0) {
            apps.items[position] = apps.items[position - 1];
            --position;
        }
        apps.items[position] = item;
    }
    apps.error = hr;
    return hr;
}

HRESULT EnumerateAudioOutputs(AudioOutputList& outputs) {
    outputs = AudioOutputList{};
    AudioComScope com;
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDeviceCollection* endpoints = nullptr;
    IMMDevice* defaultEndpoint = nullptr;
    wchar_t* defaultId = nullptr;
    HRESULT hr = com.Result();
    if (SUCCEEDED(hr)) hr = MakeEnumerator(&enumerator);
    if (SUCCEEDED(hr) && SUCCEEDED(enumerator->GetDefaultAudioEndpoint(
            eRender, eConsole, &defaultEndpoint))) defaultEndpoint->GetId(&defaultId);
    if (SUCCEEDED(hr)) hr = enumerator->EnumAudioEndpoints(
        eRender, DEVICE_STATE_ACTIVE, &endpoints);
    UINT count = 0;
    if (SUCCEEDED(hr)) hr = endpoints->GetCount(&count);
    for (UINT index = 0; SUCCEEDED(hr) && index < count &&
            outputs.count < kMaxAudioOutputs; ++index) {
        IMMDevice* endpoint = nullptr;
        IPropertyStore* properties = nullptr;
        wchar_t* id = nullptr;
        PROPVARIANT name{}, interfaceName{}, description{};
        HRESULT item = endpoints->Item(index, &endpoint);
        if (SUCCEEDED(item)) item = endpoint->GetId(&id);
        if (SUCCEEDED(item)) item = endpoint->OpenPropertyStore(STGM_READ, &properties);
        if (SUCCEEDED(item)) item = properties->GetValue(PKEY_Device_FriendlyName, &name);
        if (SUCCEEDED(item) && id && wcslen(id) < kAudioEndpointIdChars) {
            auto& output = outputs.items[outputs.count++];
            wcsncpy_s(output.id, id, _TRUNCATE);
            wcsncpy_s(output.name, name.vt == VT_LPWSTR && name.pwszVal
                ? name.pwszVal : id, _TRUNCATE);
            output.defaultOutput = defaultId && _wcsicmp(id, defaultId) == 0;
            // The vendor interface name and endpoint description remain useful
            // when a user renames the endpoint's friendly label in Windows.
            properties->GetValue(PKEY_DeviceInterface_FriendlyName, &interfaceName);
            properties->GetValue(PKEY_Device_DeviceDesc, &description);
            const wchar_t* vendor = interfaceName.vt == VT_LPWSTR
                ? interfaceName.pwszVal : nullptr;
            const wchar_t* pin = description.vt == VT_LPWSTR
                ? description.pwszVal : nullptr;
            output.streamComponent = IsSupportedStreamComponent(vendor, pin,
                name.vt == VT_LPWSTR ? name.pwszVal : nullptr);
            output.stereoStreamComponent = output.streamComponent &&
                (!pin || _wcsicmp(pin, L"CABLE In 16 Ch") != 0);
        }
        PropVariantClear(&name);
        PropVariantClear(&interfaceName);
        PropVariantClear(&description);
        CoTaskMemFree(id);
        ReleaseCom(properties);
        ReleaseCom(endpoint);
    }
    CoTaskMemFree(defaultId);
    ReleaseCom(defaultEndpoint);
    ReleaseCom(endpoints);
    ReleaseCom(enumerator);
    outputs.error = hr;
    return hr;
}

HRESULT ResolveStreamAudioEndpoint(wchar_t* id, UINT idChars) {
    if (!id || !idChars) return E_INVALIDARG;
    id[0] = L'\0';
    AudioOutputList outputs;
    const HRESULT result = EnumerateAudioOutputs(outputs);
    if (FAILED(result)) return result;
    return SelectStreamAudioEndpoint(outputs, id, idChars);
}

bool IsStreamAudioEndpoint(const wchar_t* id) {
    if (!id || !id[0]) return false;
    AudioOutputList outputs;
    if (FAILED(EnumerateAudioOutputs(outputs))) return false;
    for (UINT index = 0; index < outputs.count; ++index) {
        if (_wcsicmp(outputs.items[index].id, id) == 0) {
            return outputs.items[index].streamComponent;
        }
    }
    return false;
}

} // namespace fcs::host

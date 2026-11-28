#include "pch.h"

#include "core/Log.h"
#include "shell/StartupTask.h"

#include <oleauto.h>
#include <taskschd.h>

namespace litedock {

namespace {

// Owner for the handful of BSTRs that cross the Task Scheduler API. Every ITaskService string out
// parameter is SysAllocString'd, so plain std::wstring is not usable without a leak.
class Bstr {
public:
    explicit Bstr(const std::wstring& s) noexcept
        : m_b(SysAllocStringLen(s.c_str(), static_cast<UINT>(s.size()))) {}
    explicit Bstr(const wchar_t* s) noexcept : m_b(SysAllocString(s ? s : L"")) {}
    ~Bstr() {
        if (m_b) SysFreeString(m_b);
    }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    operator BSTR() const noexcept { return m_b; }

private:
    BSTR m_b = nullptr;
};

std::wstring TakeBstr(BSTR b) {
    if (!b) return {};
    std::wstring out(b, SysStringLen(b));
    SysFreeString(b);
    return out;
}

// "MACHINE\User": a logon trigger needs a concrete user, and an interactive-token principal cannot
// be resolved from an empty string.
std::wstring CurrentUser() {
    wchar_t buf[256]{};
    DWORD n = static_cast<DWORD>(std::size(buf));
    if (!GetUserNameW(buf, &n)) return {};
    return buf;
}

bool ConnectService(winrt::com_ptr<ITaskService>& svc) {
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(svc.put()))) ||
        !svc) {
        return false;
    }
    // Connecting to the local machine needs four VT_EMPTY variants; anything else is a remote target.
    return SUCCEEDED(svc->Connect(VARIANT{}, VARIANT{}, VARIANT{}, VARIANT{}));
}

winrt::com_ptr<IRegisteredTask> FindTask(ITaskService* svc) {
    winrt::com_ptr<ITaskFolder> root;
    if (!svc || FAILED(svc->GetFolder(Bstr(L"\\"), root.put())) || !root) return nullptr;
    winrt::com_ptr<IRegisteredTask> task;
    if (FAILED(root->GetTask(Bstr(kStartupTaskName), task.put())) || !task) return nullptr;
    return task;
}

// Builds the task definition. RunLevel is a parameter because Highest falls back to Limited when the
// account is not in the administrators group.
winrt::com_ptr<ITaskDefinition> BuildDefinition(TASK_RUNLEVEL_TYPE runLevel, const std::wstring& exePath) {
    winrt::com_ptr<ITaskService> svc;
    if (!ConnectService(svc)) return nullptr;

    winrt::com_ptr<ITaskDefinition> def;
    if (FAILED(svc->NewTask(0, def.put())) || !def) return nullptr;

    winrt::com_ptr<IRegistrationInfo> reg;
    if (SUCCEEDED(def->get_RegistrationInfo(reg.put())) && reg) {
        reg->put_Author(Bstr(L"LiteDock"));
        reg->put_Description(Bstr(L"Starts the LiteDock shell as soon as the logon session exists, "
                                  L"in parallel with explorer.exe."));
    }

    winrt::com_ptr<IPrincipal> principal;
    if (SUCCEEDED(def->get_Principal(principal.put())) && principal) {
        principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
        principal->put_RunLevel(runLevel);
    }

    winrt::com_ptr<ITaskSettings> settings;
    if (SUCCEEDED(def->get_Settings(settings.put())) && settings) {
        settings->put_Enabled(VARIANT_TRUE);
        settings->put_StartWhenAvailable(VARIANT_FALSE);
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        settings->put_AllowHardTerminate(VARIANT_TRUE);
        settings->put_ExecutionTimeLimit(Bstr(L"PT0S"));  // shell replacement: never time out
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        settings->put_Priority(8);  // above the default (7) so the dock outruns other launch items
        settings->put_RestartCount(2);
        settings->put_RestartInterval(Bstr(L"PT1M"));  // Task Scheduler rejects anything shorter
        winrt::com_ptr<IIdleSettings> idle;
        if (SUCCEEDED(settings->get_IdleSettings(idle.put())) && idle) {
            idle->put_StopOnIdleEnd(VARIANT_FALSE);
        }
    }

    winrt::com_ptr<ITriggerCollection> triggers;
    if (FAILED(def->get_Triggers(triggers.put())) || !triggers) return nullptr;
    winrt::com_ptr<ITrigger> trigger;
    if (FAILED(triggers->Create(TASK_TRIGGER_LOGON, trigger.put())) || !trigger) return nullptr;
    winrt::com_ptr<ILogonTrigger> logon;
    if (SUCCEEDED(trigger->QueryInterface(IID_PPV_ARGS(logon.put()))) && logon) {
        logon->put_Id(Bstr(L"LiteDockLogon"));
        logon->put_Delay(Bstr(L"PT0S"));
        const std::wstring user = CurrentUser();
        if (!user.empty()) logon->put_UserId(Bstr(user));
    }

    winrt::com_ptr<IActionCollection> actions;
    if (FAILED(def->get_Actions(actions.put())) || !actions) return nullptr;
    winrt::com_ptr<IAction> action;
    if (FAILED(actions->Create(TASK_ACTION_EXEC, action.put())) || !action) return nullptr;
    winrt::com_ptr<IExecAction> exec;
    if (FAILED(action->QueryInterface(IID_PPV_ARGS(exec.put()))) || !exec) return nullptr;
    exec->put_Path(Bstr(exePath));
    exec->put_Arguments(Bstr(std::wstring{}));
    exec->put_WorkingDirectory(Bstr(std::filesystem::path(exePath).parent_path().wstring()));

    return def;
}

bool RegisterDefinition(ITaskDefinition* def) {
    winrt::com_ptr<ITaskService> svc;
    if (!ConnectService(svc) || !def) return false;

    winrt::com_ptr<ITaskFolder> root;
    if (FAILED(svc->GetFolder(Bstr(L"\\"), root.put())) || !root) return false;

    BSTR userBstr = SysAllocString(CurrentUser().c_str());
    VARIANT userVar{};
    userVar.vt = VT_BSTR;
    userVar.bstrVal = userBstr;

    winrt::com_ptr<IRegisteredTask> registered;
    const HRESULT hr = root->RegisterTaskDefinition(Bstr(kStartupTaskName), def, TASK_CREATE_OR_UPDATE, userVar,
                                                    VARIANT{}, TASK_LOGON_INTERACTIVE_TOKEN, VARIANT{},
                                                    registered.put());
    if (userBstr) SysFreeString(userBstr);
    if (FAILED(hr)) {
        LD_LOG(L"StartupTask: RegisterTaskDefinition failed 0x%08X", static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

}  // namespace

bool IsStartupTaskInstalled() {
    winrt::com_ptr<ITaskService> svc;
    if (!ConnectService(svc)) return false;
    return FindTask(svc.get()) != nullptr;
}

bool InstallStartupTask(const std::wstring& exePath) {
    if (exePath.empty()) return false;
    // Deliberately a limited task. LiteDock needs no elevation, and an elevated shell process could not
    // be managed by the unelevated tools around it; the speed comes from the logon trigger, not RunLevel.
    auto def = BuildDefinition(TASK_RUNLEVEL_LUA, exePath);
    return def && RegisterDefinition(def.get());
}

bool RemoveStartupTask() {
    winrt::com_ptr<ITaskService> svc;
    if (!ConnectService(svc)) return false;
    winrt::com_ptr<ITaskFolder> root;
    if (FAILED(svc->GetFolder(Bstr(L"\\"), root.put())) || !root) return false;
    const HRESULT hr = root->DeleteTask(Bstr(kStartupTaskName), 0);
    // A missing task is the desired end state.
    return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

std::wstring QueryStartupTaskPath() {
    winrt::com_ptr<ITaskService> svc;
    if (!ConnectService(svc)) return {};
    auto task = FindTask(svc.get());
    if (!task) return {};

    winrt::com_ptr<ITaskDefinition> def;
    if (FAILED(task->get_Definition(def.put())) || !def) return {};
    winrt::com_ptr<IActionCollection> actions;
    if (FAILED(def->get_Actions(actions.put())) || !actions) return {};

    LONG count = 0;
    if (FAILED(actions->get_Count(&count))) return {};
    for (LONG i = 1; i <= count; ++i) {
        winrt::com_ptr<IAction> action;
        if (FAILED(actions->get_Item(i, action.put())) || !action) continue;
        winrt::com_ptr<IExecAction> exec;
        if (FAILED(action->QueryInterface(IID_PPV_ARGS(exec.put()))) || !exec) continue;
        BSTR path = nullptr;
        if (SUCCEEDED(exec->get_Path(&path))) return TakeBstr(path);
    }
    return {};
}

}  // namespace litedock

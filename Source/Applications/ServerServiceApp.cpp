// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"
#include "Server.h"
#include "Settings.h"

#if FO_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif
#include "WinApiUndef.inc"

FO_USING_NAMESPACE();

#if FO_WINDOWS
static constexpr std::chrono::milliseconds SERVICE_STOP_POLL_INTERVAL {1};
static constexpr DWORD SERVICE_PENDING_WAIT_HINT_MS {600000};
static constexpr wchar_t ServiceName[] {L"FOnlineServer"};

// Shared by the thread of the service and the control handler, which Windows calls on the main thread
struct ServerServiceAppData
{
    mutex StatusLocker {};
    SERVICE_STATUS_HANDLE FOServiceStatusHandle FO_TSA_GUARDED_BY(StatusLocker) {};
    uint32_t LastState FO_TSA_GUARDED_BY(StatusLocker) {SERVICE_START_PENDING};
    uint32_t CheckPoint FO_TSA_GUARDED_BY(StatusLocker) {};
};
FO_GLOBAL_DATA(ServerServiceAppData, Data);

static VOID WINAPI FOServiceCtrlHandler(DWORD opcode);
static void SetFOServiceStatus(uint32_t state);

// InitApp may run only once in a process, so main leaves it to the service, which knows the arguments of its start as well
static void InitServiceApp(DWORD argc, LPTSTR* argv)
{
    size_t arg_count {numeric_cast<size_t>(argc)};
    auto service_argv {make_nptr(argv)};
    FO_VERIFY_AND_THROW(arg_count == 0 || service_argv, "Service argument vector is null with a non-zero argument count");

    vector<string> arg_storage {};

    // The first argument is the name of the service
    for (size_t i {1}; i < arg_count; ++i) {
        auto service_arg {make_nptr(service_argv[i])};
        FO_VERIFY_AND_THROW(service_arg, "Service argument string is null");
        arg_storage.emplace_back(strex().parse_wide_char(service_arg));
    }

    // The registered command line comes first, so the arguments of this start win over it, except for
    // Common.UserWritablePath, whose first value counts
    ProgramArgs program_args {0, nullptr};
    vector<CommandLineArg> arg_pointers {};

    for (CommandLineArg arg : program_args.GetArgs()) {
        arg_pointers.emplace_back(arg);
    }
    for (string& arg : arg_storage) {
        arg_pointers.emplace_back(arg.data());
    }

    CommandLineArgs service_args {arg_pointers};
    InitApp(service_args, AppInitFlags::PrebakeResources);
}

// The whole life of the server. Its own try block reports a failure before the server is destroyed
static void ServerEntry()
{
    auto settings {make_ptr(&GetApp()->Settings)};
    auto server {safe_alloc::make_refcounted<ServerEngine>(settings, GetServerResources(*settings))};

    try {
        while (!server->IsStarted() && !server->IsStartingError() && !GetApp()->IsQuitRequested()) {
            coarse_sleep(SERVICE_STOP_POLL_INTERVAL);
        }

        if (server->IsStarted()) {
            SetFOServiceStatus(SERVICE_RUNNING);
            GetApp()->WaitForRequestedQuit();
        }
        else if (server->IsStartingError()) {
            logging::write(logging::type::error, "Server startup failed, shutting down");
            GetApp()->RequestQuit(false);
        }

        server->Shutdown();
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static VOID WINAPI FOServiceStart(DWORD argc, LPTSTR* argv)
{
    try {
        // Windows wants the first report at once and InitApp may take minutes, so what the report needs is created here
        (void)global_data::create();

        SERVICE_STATUS_HANDLE status_handle {::RegisterServiceCtrlHandlerW(ServiceName, FOServiceCtrlHandler)};

        FO_VERIFY_AND_THROW(status_handle != nullptr, "Windows did not register the control handler of the service", ::GetLastError());

        {
            scoped_lock locker {Data->StatusLocker};

            Data->FOServiceStatusHandle = status_handle;
        }

        SetFOServiceStatus(SERVICE_START_PENDING);
        InitServiceApp(argc, argv);

        // Windows calls this function by a pointer, so it asks itself whether the server may change the world
        WorldChangeBan::VerifyInactive();
        ServerEntry();

        // Windows may end the process at any moment after the report, so the log is complete before it
        logging::set_async_writing(false);
        SetFOServiceStatus(SERVICE_STOPPED);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}
#endif

#if !FO_TESTING_APP
int main(int argc, char** argv)
#else
[[maybe_unused]] static auto ServerServiceApp(CommandLineArgs args) -> int
#endif
{
#if !FO_TESTING_APP
    ProgramArgs program_args {numeric_cast<int32_t>(argc), argv};
    CommandLineArgs args {program_args.GetArgs()};
#endif

    try {
#if FO_WINDOWS
        if (args.GetSettingValue(CommandLineSettings::ServerServiceStart).has_value()) {
            // Start, with a copy of the name because the table wants changeable text
            wstring service_name {ServiceName};
            SERVICE_TABLE_ENTRY dispatch_table[] {{service_name.data(), FOServiceStart}, {nullptr, nullptr}};
            BOOL connected {::StartServiceCtrlDispatcherW(dispatch_table)};
            FO_VERIFY_AND_THROW(connected != FALSE, "Windows did not start this process as a service", ::GetLastError());

            exit_app(GetApp()->GetRequestedQuitSuccess());
        }
#endif

        InitApp(args, AppInitFlags::PrebakeResources);

#if FO_WINDOWS
        if (args.GetSettingValue(CommandLineSettings::ServerServiceDelete).has_value()) {
            // Delete
            SC_HANDLE manager {::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS)};
            if (manager == nullptr) {
                ::MessageBoxW(nullptr, L"Can't open service manager", ServiceName, MB_OK | MB_ICONHAND);
                return 1;
            }

            SC_HANDLE service {::OpenServiceW(manager, ServiceName, DELETE)};
            if (service == nullptr) {
                ::CloseServiceHandle(manager);
                return 0;
            }

            bool error {(::DeleteService(service) == FALSE)};
            if (!error) {
                ::MessageBoxW(nullptr, L"Service deleted", ServiceName, MB_OK | MB_ICONASTERISK);
            }
            else {
                ::MessageBoxW(nullptr, L"Can't delete service", ServiceName, MB_OK | MB_ICONHAND);
            }

            ::CloseServiceHandle(service);
            ::CloseServiceHandle(manager);

            if (error) {
                return 1;
            }
        }
        else {
            // Register or manage service
            SC_HANDLE manager {::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS)};
            if (manager == nullptr) {
                ::MessageBoxW(nullptr, L"Can't open service manager", ServiceName, MB_OK | MB_ICONHAND);
                return 1;
            }

            // Manage service
            SC_HANDLE service {::OpenServiceW(manager, ServiceName, SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_START)};
            bool error {false};

            // Evaluate service path
            constexpr DWORD buf_len {4096 * 2};
            wchar_t buf[buf_len] {};
            ::GetModuleFileNameW(nullptr, buf, buf_len);
            wstring service_start_arg {strex(" --{}", CommandLineSettings::ServerServiceStart).to_wide_char()};
            wstring path {wstring(L"\"").append(buf).append(L"\" ").append(::GetCommandLineW()).append(service_start_arg)};
            auto path_cstr {make_ptr(path.c_str())};

            // Change executable path, if changed
            if (service != nullptr) {
                alignas(QUERY_SERVICE_CONFIGW) uint8_t service_cfg_buf[8192] {};
                auto service_cfg_storage {make_ptr(service_cfg_buf)};
                auto service_cfg {service_cfg_storage.reinterpret_as<QUERY_SERVICE_CONFIGW>()};

                if (DWORD dw {0}; ::QueryServiceConfigW(service, service_cfg.get(), 8192, &dw) == 0) {
                    error = true;
                }
                else if (path != service_cfg->lpBinaryPathName) {
                    if (::ChangeServiceConfigW(service, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, path_cstr.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == FALSE) {
                        error = true;
                    }
                }
            }

            // Register service
            if (service == nullptr) {
                service = ::CreateServiceW(manager, ServiceName, ServiceName, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, path_cstr.get(), nullptr, nullptr, nullptr, nullptr, nullptr);

                if (service == nullptr) {
                    error = true;
                }

                if (service != nullptr) {
                    ::MessageBoxW(nullptr, L"Service registered", ServiceName, MB_OK | MB_ICONASTERISK);
                }
                else {
                    ::MessageBoxW(nullptr, L"Unable to register service", ServiceName, MB_OK | MB_ICONHAND);
                }
            }

            // Close handles
            if (service != nullptr) {
                ::CloseServiceHandle(service);
            }

            ::CloseServiceHandle(manager);

            if (error) {
                return 1;
            }
        }
#else
        FO_VERIFY_AND_THROW(false, "Invalid OS");
#endif
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }

    return 0;
}

#if FO_WINDOWS
static VOID WINAPI FOServiceCtrlHandler(DWORD opcode)
{
    try {
        if (opcode == SERVICE_CONTROL_STOP || opcode == SERVICE_CONTROL_SHUTDOWN) {
            SetFOServiceStatus(SERVICE_STOP_PENDING);
            GetApp()->RequestQuit();
        }
        else {
            SetFOServiceStatus(0);
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static void SetFOServiceStatus(uint32_t state)
{
    // Held until Windows has the report, so the reports of both threads arrive in the order of the states
    scoped_lock locker {Data->StatusLocker};

    // The handler may be called before its handle is stored, and nothing may follow the end of the service
    if (Data->FOServiceStatusHandle == nullptr || Data->LastState == SERVICE_STOPPED) {
        return;
    }
    // A guard only: the service takes no stop before RUNNING is reported, so a start cannot be stopped
    if (Data->LastState == SERVICE_STOP_PENDING && state == SERVICE_RUNNING) {
        return;
    }

    if (state == 0) {
        state = Data->LastState;
    }
    else {
        Data->LastState = state;
    }

    SERVICE_STATUS status {};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwWin32ExitCode = 0;
    status.dwServiceSpecificExitCode = 0;
    status.dwWaitHint = 0;
    status.dwCheckPoint = 0;
    status.dwControlsAccepted = 0;

    if (state == SERVICE_RUNNING) {
        status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    }
    if (state != SERVICE_RUNNING && state != SERVICE_STOPPED) {
        status.dwCheckPoint = ++Data->CheckPoint;
        status.dwWaitHint = SERVICE_PENDING_WAIT_HINT_MS;
    }
    // The other server applications give the same result with their exit code
    if (state == SERVICE_STOPPED && !GetApp()->GetRequestedQuitSuccess()) {
        status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
        status.dwServiceSpecificExitCode = 1;
    }

    ::SetServiceStatus(Data->FOServiceStatusHandle, &status);
}
#endif

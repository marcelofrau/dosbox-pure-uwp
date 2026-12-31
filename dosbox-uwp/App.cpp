#include "pch.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "App.h"
#include <ppltasks.h>

namespace
{
std::wstring ParseProtocolCmdW(std::wstring_view cmd)
{
	if (cmd.empty() || cmd.find(L'\0') != std::wstring_view::npos)
		return {};

	std::wistringstream stream{ std::wstring(cmd) };
	std::vector<std::wstring> args;
	for (std::wstring token; stream >> std::quoted(token, L'"', L'\0');)
	{
		if (!token.empty())
			args.push_back(std::move(token));
	}
	if (args.empty())
		return {};

	std::wstring firstLower = args.front();
	std::transform(firstLower.begin(), firstLower.end(), firstLower.begin(),
		[](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
	auto endsWith = [](const std::wstring& s, const std::wstring& suffix) {
		return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
	};
	if (endsWith(firstLower, L".exe") || firstLower == L"dosboxpure" || firstLower == L"dosbox-pure" || firstLower == L"dosbox")
	{
		args.erase(args.begin());
	}

	std::wstring path;
	bool afterDoubleDash = false;
	for (size_t i = 0; i < args.size(); ++i)
	{
		const std::wstring& arg = args[i];
		if (!afterDoubleDash)
		{
			if (arg == L"--")
			{
				afterDoubleDash = true;
				continue;
			}
			if (arg.rfind(L"--exec=", 0) == 0)
				return arg.substr(7);
			if (arg == L"-e" || arg == L"--exec")
			{
				if (i + 1 < args.size())
					return args[i + 1];
				continue;
			}
			if (!arg.empty() && arg[0] == L'-')
				continue;
		}
		if (!path.empty())
			path += L' ';
		path += arg;
	}
	return path;
}

bool IsValidLaunchUriW(std::wstring_view uri)
{
	if (uri.empty())
		return false;
	const size_t colon = uri.find(L':');
	if (colon == std::wstring_view::npos || colon == 0)
		return false;
	if (!std::iswalpha(uri[0]))
		return false;
	for (size_t i = 1; i < colon; ++i)
	{
		const wchar_t c = uri[i];
		if (!std::iswalnum(c) && c != L'+' && c != L'-' && c != L'.')
			return false;
	}
	for (wchar_t c : uri)
	{
		if (c <= 0x20 || c == 0x7F)
			return false;
	}
	return true;
}

std::string WideToUtf8Simple(const std::wstring& ws)
{
	if (ws.empty())
		return {};
	int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
	if (len <= 0)
		return {};
	std::string out((size_t)len, '\0');
	WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), &out[0], len, nullptr, nullptr);
	return out;
}
} // namespace

using namespace dosbox_uwp;

using namespace concurrency;
using namespace Windows::ApplicationModel;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::UI::Core;
using namespace Windows::UI::Input;
using namespace Windows::System;
using namespace Windows::Foundation;
using namespace Windows::Graphics::Display;
using namespace Windows::System::Display;

// The main function is only used to initialize our IFrameworkView class.
[Platform::MTAThread]
int main(Platform::Array<Platform::String^>^)
{
	auto direct3DApplicationSource = ref new Direct3DApplicationSource();
	CoreApplication::Run(direct3DApplicationSource);
	return 0;
}

IFrameworkView^ Direct3DApplicationSource::CreateView()
{
	return ref new App();
}

App::App() :
	m_windowClosed(false),
	m_windowVisible(true),
	m_perfFrequency{},
	m_lastFrameTime{},
	m_targetFrameMs(0.0)
{
	QueryPerformanceFrequency(&m_perfFrequency);
}

// The first method called when the IFrameworkView is being created.
void App::Initialize(CoreApplicationView^ applicationView)
{
	LogInit();

	applicationView->Activated +=
		ref new TypedEventHandler<CoreApplicationView^, IActivatedEventArgs^>(this, &App::OnActivated);

	CoreApplication::Suspending +=
		ref new EventHandler<SuspendingEventArgs^>(this, &App::OnSuspending);

	CoreApplication::Resuming +=
		ref new EventHandler<Platform::Object^>(this, &App::OnResuming);

	m_deviceResources = std::make_shared<DX::DeviceResources>();

	// Keep the display/screen awake while the app is running (Xbox dim/idle timer).
	// Released on suspend, re-acquired on resume.
	m_displayRequest = ref new DisplayRequest();
	m_displayRequest->RequestActive();
	spdlog::info("DisplayRequest active (screen stays awake)");

	QueryPerformanceFrequency(&m_perfFrequency);
	QueryPerformanceCounter(&m_lastFrameTime);
	m_targetFrameMs = 1000.0 / 70.0; // default 70fps, updated once core reports timing

	spdlog::debug("[App] Initialize done");
}

// Called when the CoreWindow object is created (or re-created).
void App::SetWindow(CoreWindow^ window)
{
	spdlog::debug("[App] SetWindow");

	window->SizeChanged += 
		ref new TypedEventHandler<CoreWindow^, WindowSizeChangedEventArgs^>(this, &App::OnWindowSizeChanged);

	window->VisibilityChanged +=
		ref new TypedEventHandler<CoreWindow^, VisibilityChangedEventArgs^>(this, &App::OnVisibilityChanged);

	window->Closed += 
		ref new TypedEventHandler<CoreWindow^, CoreWindowEventArgs^>(this, &App::OnWindowClosed);

	window->KeyDown +=
		ref new TypedEventHandler<CoreWindow^, KeyEventArgs^>(this, &App::OnKeyDown);

	window->KeyUp +=
		ref new TypedEventHandler<CoreWindow^, KeyEventArgs^>(this, &App::OnKeyUp);

	window->Dispatcher->AcceleratorKeyActivated +=
		ref new TypedEventHandler<CoreDispatcher^, AcceleratorKeyEventArgs^>(this, &App::OnAcceleratorKeyActivated);

#ifdef MOUSE_SUPPORT
	window->PointerMoved +=
		ref new TypedEventHandler<CoreWindow^, PointerEventArgs^>(this, &App::OnPointerMoved);
	window->PointerPressed +=
		ref new TypedEventHandler<CoreWindow^, PointerEventArgs^>(this, &App::OnPointerPressed);
	window->PointerReleased +=
		ref new TypedEventHandler<CoreWindow^, PointerEventArgs^>(this, &App::OnPointerReleased);
	window->PointerWheelChanged +=
		ref new TypedEventHandler<CoreWindow^, PointerEventArgs^>(this, &App::OnPointerWheelChanged);

	// Xbox + Windows: cursor hidden from start — DOS apps + PUREMENU render own cursor
	window->PointerCursor = nullptr;
	spdlog::debug("[App] CoreCursor(nullptr)");
#endif

	DisplayInformation^ currentDisplayInformation = DisplayInformation::GetForCurrentView();

	currentDisplayInformation->DpiChanged +=
		ref new TypedEventHandler<DisplayInformation^, Object^>(this, &App::OnDpiChanged);

	currentDisplayInformation->OrientationChanged +=
		ref new TypedEventHandler<DisplayInformation^, Object^>(this, &App::OnOrientationChanged);

	DisplayInformation::DisplayContentsInvalidated +=
		ref new TypedEventHandler<DisplayInformation^, Object^>(this, &App::OnDisplayContentsInvalidated);

	m_deviceResources->SetWindow(window);

	SystemNavigationManager^ nav = SystemNavigationManager::GetForCurrentView();
	nav->BackRequested +=
		ref new EventHandler<BackRequestedEventArgs^>(this, &App::OnBackRequested);

	spdlog::debug("[App] SetWindow done");
}

// Initializes scene resources, or loads a previously saved app state.
void App::Load(Platform::String^ entryPoint)
{
	if (m_main == nullptr)
	{
		m_main = std::unique_ptr<dosbox_uwpMain>(new dosbox_uwpMain(m_deviceResources));
		m_main->SetReturnToFrontendCallback([this]() {
			RequestExitToFrontend();
		});
		m_main->SetHasLaunchOnExit(m_launchOnExit && !m_launchOnExit->IsEmpty());
		if (!m_pendingProtocolRom.empty())
		{
			m_main->QueueProtocolRom(m_pendingProtocolRom);
			m_pendingProtocolRom.clear();
		}
	}
	spdlog::debug("[App] Load done");
}

// This method is called after the window becomes active.
void App::Run()
{
	spdlog::debug("[App] Run enter");

	while (!m_windowClosed)
	{
		if (m_exitRequested)
		{
			CoreWindow::GetForCurrentThread()->Dispatcher->ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
			Sleep(16);
			continue;
		}
		if (m_windowVisible)
		{
			CoreWindow::GetForCurrentThread()->Dispatcher->ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);

			m_main->Update();

			if (m_main->Render())
			{
				LARGE_INTEGER pt1, pt2;
				QueryPerformanceCounter(&pt1);
				m_deviceResources->Present(m_deviceResources->GetSyncInterval(), 0);
				QueryPerformanceCounter(&pt2);
				float presentMs = (float)((double)(pt2.QuadPart - pt1.QuadPart) * 1000.0 / (double)m_perfFrequency.QuadPart);
				m_main->RecordPresentMs(presentMs);
			}

			// UI thread pacing. The emulation thread is paced by the blocking
			// audio Write() on its own thread — the UI must NOT call retro_run.
			// Without this the Present(0,0) loop spins at thousands of fps
			// (audio-master, default) or when nothing is loaded.
			// When vsync is on, Present(1,0) already blocks at the display
			// rate, so no manual pacing is needed.
			if (m_deviceResources->GetSyncInterval() == 0)
			{
				double targetMs = (m_main && m_main->IsLoaded())
					? (1000.0 / max(m_main->GetTargetFps(), 1.0))
					: 16.6; // 60fps floor when nothing loaded
				LARGE_INTEGER now;
				QueryPerformanceCounter(&now);
				double elapsedMs = (double)(now.QuadPart - m_lastFrameTime.QuadPart) * 1000.0 / m_perfFrequency.QuadPart;
				m_lastFrameTime = now;
				double remain = targetMs - elapsedMs;
				if (remain > 0.0)
					Sleep((DWORD)ceil(remain));
				else
					Sleep(1); // always yield — avoid 100% spin on skipped frames
			}

			m_main->ProcessPendingLoad();
		}
		else
		{
			CoreWindow::GetForCurrentThread()->Dispatcher->ProcessEvents(CoreProcessEventsOption::ProcessOneAndAllPending);
		}
	}

	spdlog::debug("[App] Run exit");
}

// Required for IFrameworkView.
// Terminate events do not cause Uninitialize to be called. It will be called if your IFrameworkView
// class is torn down while the app is in the foreground.
void App::Uninitialize()
{
}

// Application lifecycle event handlers.

Windows::Foundation::IAsyncOperation<bool>^ App::ReturnToFrontend()
{
	if (!m_launchOnExit || m_launchOnExit->IsEmpty())
		return nullptr;

	Platform::String^ target = m_launchOnExit;
	m_launchOnExit = L"";
	if (m_main)
		m_main->SetHasLaunchOnExit(false);
	try
	{
		spdlog::info("[Protocol] Returning to frontend: {}", WideToUtf8Simple(target->Data()));
		auto launch = Windows::System::Launcher::LaunchUriAsync(ref new Uri(target));
		m_exitRequested = true;
		return launch;
	}
	catch (Platform::Exception^)
	{
		return nullptr;
	}
}

void App::RequestExitToFrontend()
{
	if (m_main)
		m_main->ShutdownNow();
	auto launch = ReturnToFrontend();
	if (launch)
	{
		launch->Completed = ref new Windows::Foundation::AsyncOperationCompletedHandler<bool>(
			[](Windows::Foundation::IAsyncOperation<bool>^, Windows::Foundation::AsyncStatus) {
				CoreApplication::Exit();
			});
	}
	else
	{
		CoreApplication::Exit();
	}
}

void App::OnActivated(CoreApplicationView^ applicationView, IActivatedEventArgs^ args)
{
	if (args && args->Kind == ActivationKind::Protocol)
	{
		try
		{
			auto protocolArgs = safe_cast<ProtocolActivatedEventArgs^>(args);
			auto query = protocolArgs->Uri->QueryParsed;
			bool sawCmd = false;
			bool sawExit = false;
			std::wstring romPath;
			Platform::String^ exitUri = L"";

			for (uint32_t i = 0; i < query->Size; ++i)
			{
				auto entry = query->GetAt(i);
				if (entry->Name == L"forceExit")
				{
					spdlog::info("[Protocol] forceExit requested");
					if (m_main)
						m_main->ShutdownNow();
					CoreApplication::Exit();
					return;
				}
				else if (entry->Name == L"cmd")
				{
					sawCmd = true;
					romPath = ParseProtocolCmdW(std::wstring_view(entry->Value->Data(), entry->Value->Length()));
				}
				else if (entry->Name == L"launchOnExit")
				{
					sawExit = true;
					std::wstring_view sv(entry->Value->Data(), entry->Value->Length());
					if (IsValidLaunchUriW(sv))
						exitUri = entry->Value;
				}
			}

			if (sawExit)
			{
				m_launchOnExit = exitUri;
			}
			else if (sawCmd)
			{
				m_launchOnExit = L"";
			}

			if (m_main)
				m_main->SetHasLaunchOnExit(m_launchOnExit && !m_launchOnExit->IsEmpty());

			if (!romPath.empty())
			{
				spdlog::info("[Protocol] Activated with ROM: {}", WideToUtf8Simple(romPath));
				if (m_main)
				{
					if (!m_main->IsLoaded())
						m_main->QueueProtocolRom(romPath);
				}
				else
				{
					m_pendingProtocolRom = std::move(romPath);
				}
			}
			if (m_launchOnExit && !m_launchOnExit->IsEmpty())
			{
				spdlog::info("[Protocol] launchOnExit set to: {}", WideToUtf8Simple(m_launchOnExit->Data()));
			}
		}
		catch (Platform::Exception^)
		{
		}
	}

	// Run() won't start until the CoreWindow is activated.
	CoreWindow::GetForCurrentThread()->Activate();
}

void App::OnSuspending(Platform::Object^ sender, SuspendingEventArgs^ args)
{
	// Save app state asynchronously after requesting a deferral. Holding a deferral
	// indicates that the application is busy performing suspending operations. Be
	// aware that a deferral may not be held indefinitely. After about five seconds,
	// the app will be forced to exit.
	SuspendingDeferral^ deferral = args->SuspendingOperation->GetDeferral();

	// The system only suspends a visible app to close it (e.g. Guide -> Quit).
	// Going Home hides the app first (m_windowVisible == false).
	auto frontend = m_windowVisible ? ReturnToFrontend() : nullptr;

	// Pause the emulation thread immediately (UI thread); it will resume on OnResuming.
	if (m_main)
		m_main->PauseEmulation();

	// Allow the screen to dim again once suspended.
	if (m_displayRequest)
		m_displayRequest->RequestRelease();

	create_task([this, deferral, frontend]()
	{
        m_deviceResources->Trim();

		if (frontend)
		{
			frontend->Completed = ref new Windows::Foundation::AsyncOperationCompletedHandler<bool>(
				[deferral](Windows::Foundation::IAsyncOperation<bool>^, Windows::Foundation::AsyncStatus) {
					deferral->Complete();
				});
		}
		else
		{
			deferral->Complete();
		}
	});
}

void App::OnResuming(Platform::Object^ sender, Platform::Object^ args)
{
	// Restore any data or state that was unloaded on suspend. By default, data
	// and state are persisted when resuming from suspend. Note that this event
	// does not occur if the app was previously terminated.

	// Resume the emulation thread paused in OnSuspending.
	if (m_main)
		m_main->ResumeEmulation();

	// Re-acquire the display-awake request after resume.
	if (m_displayRequest)
		m_displayRequest->RequestActive();

	// Insert your code here.
}

// Window event handlers.

void App::OnWindowSizeChanged(CoreWindow^ sender, WindowSizeChangedEventArgs^ args)
{
	m_deviceResources->SetLogicalSize(Size(sender->Bounds.Width, sender->Bounds.Height));
	m_main->CreateWindowSizeDependentResources();
}

void App::OnVisibilityChanged(CoreWindow^ sender, VisibilityChangedEventArgs^ args)
{
	m_windowVisible = args->Visible;
}

void App::OnWindowClosed(CoreWindow^ sender, CoreWindowEventArgs^ args)
{
	(void)ReturnToFrontend();
	LogShutdown();
	// Join the emulation thread so it stops cleanly (no retro callbacks after
	// the CoreWindow is gone). Blocks at most ~256ms (audio Write timeout).
	if (m_main)
		m_main->ShutdownNow();
	m_windowClosed = true;
}

	void App::OnBackRequested(Platform::Object^ sender, Windows::UI::Core::BackRequestedEventArgs^ args)
{
	args->Handled = true;
	if (m_main)
	{
		auto& menu = m_main->GetMenu();
		if (menu.m_fileBrowser.IsVisible())
		{
			menu.m_fileBrowser.OnBack();
		}
		// FrontendMenu is bootstrap — no toggle
	}
}

void App::OnKeyDown(CoreWindow^ sender, KeyEventArgs^ args)
{
	auto key = args->VirtualKey;

	if (key == VirtualKey::F10)
	{
		// F10 is visual-only on BIOS screen (FrontendMenu shows "F10 = Menu")
		// When game loaded, pass to core for PUREMENU
		args->Handled = true;
		if (m_main && m_main->IsLoaded())
		{
			m_main->OnKeyEvent(VirtualKey::F10, true, 0, false);
			m_main->OnKeyEvent(VirtualKey::F10, false, 0, false);
		}
		return;
	}

	if (key == VirtualKey::F12)
		args->Handled = true;

	// Ctrl+L = open file browser
	if (key == VirtualKey::L && m_ctrlHeld)
	{
		spdlog::info("[App] Ctrl+L -> file browser");
		args->Handled = true;
		if (m_main)
			m_main->ShowFileBrowser();
		return;
	}

	// Track Ctrl state for Ctrl+L
	if (key == VirtualKey::Control) m_ctrlHeld = true;

	m_main->OnKeyEvent(key, true, (uint32_t)args->KeyStatus.ScanCode, args->KeyStatus.IsExtendedKey);
}

void App::OnKeyUp(CoreWindow^ sender, KeyEventArgs^ args)
{
	auto key = args->VirtualKey;
	if (key == VirtualKey::Control) m_ctrlHeld = false;
	m_main->OnKeyEvent(key, false, (uint32_t)args->KeyStatus.ScanCode, args->KeyStatus.IsExtendedKey);
}

void App::OnAcceleratorKeyActivated(CoreDispatcher^ sender, AcceleratorKeyEventArgs^ args)
{
    // Alt (Menu) goes through accelerator path in UWP, never reaches OnKeyDown
    if (args->VirtualKey == VirtualKey::Menu)
    {
        args->Handled = true;
        bool down = (args->EventType == CoreAcceleratorKeyEventType::SystemKeyDown);
        m_main->OnKeyEvent(VirtualKey::Menu, down,
            (uint32_t)args->KeyStatus.ScanCode, args->KeyStatus.IsExtendedKey);
        return;
    }

	if (args->EventType == CoreAcceleratorKeyEventType::SystemKeyDown &&
		args->VirtualKey == VirtualKey::F10)
	{
		args->Handled = true;
		if (m_main && m_main->IsLoaded())
		{
			m_main->OnKeyEvent(VirtualKey::F10, true, 0, false);
			m_main->OnKeyEvent(VirtualKey::F10, false, 0, false);
		}
		return;
	}
}

#ifdef MOUSE_SUPPORT
void App::OnPointerMoved(CoreWindow^ sender, PointerEventArgs^ args)
{
	auto pt = args->CurrentPoint->Position;
	float normX = pt.X / sender->Bounds.Width;
	float normY = pt.Y / sender->Bounds.Height;
	if (normX < 0) normX = 0;
	if (normX > 1) normX = 1;
	if (normY < 0) normY = 0;
	if (normY > 1) normY = 1;
	if (m_main)
	{
		m_main->SetMousePointerId(args->CurrentPoint->PointerId);
		m_main->OnPointerMove(normX, normY, pt.X, pt.Y);
	}
}

void App::OnPointerPressed(CoreWindow^ sender, PointerEventArgs^ args)
{
	auto pt = args->CurrentPoint->Position;
	auto props = args->CurrentPoint->Properties;
	float normX = pt.X / sender->Bounds.Width;
	float normY = pt.Y / sender->Bounds.Height;
	if (normX < 0) normX = 0;
	if (normX > 1) normX = 1;
	if (normY < 0) normY = 0;
	if (normY > 1) normY = 1;

	if (m_main)
	{
		m_main->SetMousePointerId(args->CurrentPoint->PointerId);
		if (props->IsLeftButtonPressed)  m_main->OnPointerDown(normX, normY, 1);
		if (props->IsRightButtonPressed) m_main->OnPointerDown(normX, normY, 2);
		if (props->IsMiddleButtonPressed) m_main->OnPointerDown(normX, normY, 3);
	}

	// Hide native cursor — DOS apps + PUREMENU render their own
	sender->PointerCursor = nullptr;
	spdlog::debug("[App] PtrPress - cursor hidden");
}

void App::OnPointerReleased(CoreWindow^ sender, PointerEventArgs^ args)
{
	unsigned btn = 0;
	auto props = args->CurrentPoint->Properties;
	switch (props->PointerUpdateKind)
	{
	case PointerUpdateKind::LeftButtonReleased:  btn = 1; break;
	case PointerUpdateKind::RightButtonReleased: btn = 2; break;
	case PointerUpdateKind::MiddleButtonReleased: btn = 3; break;
	}

	if (m_main)
	{
		m_main->SetMousePointerId(args->CurrentPoint->PointerId);
		m_main->OnPointerUp(btn);
		if (!props->IsLeftButtonPressed && !props->IsRightButtonPressed && !props->IsMiddleButtonPressed)
			m_main->OnPointerRelease();
	}
}

void App::OnPointerWheelChanged(CoreWindow^ sender, PointerEventArgs^ args)
{
	int delta = args->CurrentPoint->Properties->MouseWheelDelta;
	if (m_main) m_main->OnPointerWheel(delta);
}
#endif

// DisplayInformation event handlers.

void App::OnDpiChanged(DisplayInformation^ sender, Object^ args)
{
	// Note: The value for LogicalDpi retrieved here may not match the effective DPI of the app
	// if it is being scaled for high resolution devices. Once the DPI is set on DeviceResources,
	// you should always retrieve it using the GetDpi method.
	// See DeviceResources.cpp for more details.
	m_deviceResources->SetDpi(sender->LogicalDpi);
	m_main->CreateWindowSizeDependentResources();
}

void App::OnOrientationChanged(DisplayInformation^ sender, Object^ args)
{
	m_deviceResources->SetCurrentOrientation(sender->CurrentOrientation);
	m_main->CreateWindowSizeDependentResources();
}

void App::OnDisplayContentsInvalidated(DisplayInformation^ sender, Object^ args)
{
	m_deviceResources->ValidateDevice();
}
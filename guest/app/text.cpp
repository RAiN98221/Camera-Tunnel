#include "guest/app/text.h"

#include "guest/ids.h"

namespace cameratunnel {

namespace {

std::wstring SizeAndRate(const StatusReply& host) {
    std::wstring text = std::to_wstring(host.width) + L"x" + std::to_wstring(host.height);
    const uint32_t fps = (host.fpsTimes10 + 5) / 10;
    if (fps != 0) text += L" at " + std::to_wstring(fps) + L" fps";  // unknown in the first second
    return text;
}

HostState StateOf(const GuestSnapshot& snapshot) {
    return static_cast<HostState>(snapshot.host.state);
}

void Hint(WindowText& text, Tone tone, std::wstring words) {
    text.hasHint = true;
    text.hintTone = tone;
    text.hint = std::move(words);
}

}  // namespace

std::wstring VersionText(uint32_t version) {
    return std::to_wstring(version >> 16 & 0xFF) + L"." + std::to_wstring(version >> 8 & 0xFF) +
           L"." + std::to_wstring(version & 0xFF);
}

WindowText DescribeForWindow(const GuestSnapshot& snapshot, uint32_t ownVersion) {
    WindowText text;
    StatusRow& camera = text.rows[0];
    StatusRow& host = text.rows[1];
    StatusRow& stream = text.rows[2];
    camera.label = L"Camera in this VM";
    host.label = L"Host program";
    stream.label = L"Camera stream";

    if (!snapshot.checked) {
        camera.value = host.value = stream.value = L"Checking…";
        return text;
    }

    // ---- the camera in this VM ----
    const bool installed = snapshot.camera == CameraState::Installed;
    switch (snapshot.camera) {
        case CameraState::Installed:
            camera.tone = Tone::Green;
            camera.value = snapshot.installedVersion != 0
                               ? L"Installed (version " + VersionText(snapshot.installedVersion) + L")"
                               : L"Installed (an older version)";
            text.mainButton = ownVersion > snapshot.installedVersion ? MainButton::Update
                                                                     : MainButton::Reinstall;
            text.canRemove = true;
            text.canOpenCamera = true;
            break;
        case CameraState::Incomplete:
            camera.tone = Tone::Red;
            camera.value = L"Not complete";
            text.mainButton = MainButton::Reinstall;
            text.canRemove = true;
            break;
        case CameraState::NotInstalled:
            camera.tone = Tone::Red;
            camera.value = L"Not installed";
            text.mainButton = MainButton::Install;
            break;
    }

    // ---- the host program and the stream ----
    std::wstring hostHint;
    Tone hostHintTone = Tone::Grey;
    switch (snapshot.answer) {
        case StatusAnswer::NotRunning:
            host.tone = Tone::Red;
            host.value = L"Not running";
            stream.value = L"No connection to the host";
            hostHintTone = Tone::Red;
            hostHint = L"Start Camera Tunnel on the host PC. It normally starts by itself when you "
                       L"sign in there.";
            break;
        case StatusAnswer::NoReply:
            host.tone = Tone::Red;
            host.value = L"Not answering";
            stream.value = L"No connection to the host";
            hostHintTone = Tone::Red;
            hostHint = L"The host program does not answer. On the host PC, quit Camera Tunnel and "
                       L"start it again.";
            break;
        case StatusAnswer::DifferentVersion:
            host.tone = Tone::Amber;
            host.value = L"A different version";
            stream.value = L"Not known";
            hostHintTone = Tone::Amber;
            hostHint = L"The host program and this VM app are different versions. Install the same "
                       L"version on both.";
            break;
        case StatusAnswer::Ok:
            switch (StateOf(snapshot)) {
                case HostState::Live:
                    host.tone = Tone::Green;
                    host.value = L"Running";
                    stream.tone = Tone::Green;
                    stream.value = L"Live, " + SizeAndRate(snapshot.host);
                    break;
                case HostState::Paused:
                    host.tone = Tone::Amber;
                    host.value = L"Paused";
                    stream.tone = Tone::Amber;
                    stream.value = L"Paused on the host";
                    hostHintTone = Tone::Amber;
                    hostHint = L"The camera is paused on the host PC. Resume it there from the "
                               L"Camera Tunnel icon next to the clock.";
                    break;
                case HostState::CameraProblem:
                    host.tone = Tone::Red;
                    host.value = L"Cannot open its camera";
                    stream.value = L"Waiting for the host camera";
                    hostHintTone = Tone::Red;
                    hostHint = L"On the host PC, check that NVIDIA Broadcast is running. The "
                               L"picture returns by itself.";
                    break;
                case HostState::Ready:
                default:
                    host.tone = Tone::Green;
                    host.value = L"Running";
                    stream.value = L"Idle";
                    break;
            }
            break;
    }

    // ---- one advice line: what to do first ----
    if (snapshot.camera == CameraState::NotInstalled) {
        stream.tone = Tone::Grey;
        stream.value = L"Not available until installed";
        Hint(text, Tone::Grey,
             std::wstring(L"Press Install to add the camera “") + kCameraName +
                 L"” to this VM. You only need to do this once.");
    } else if (snapshot.camera == CameraState::Incomplete) {
        stream.tone = Tone::Grey;
        stream.value = L"Not available until repaired";
        Hint(text, Tone::Red,
             std::wstring(L"Part of the camera “") + kCameraName +
                 L"” is missing in this VM. Press Reinstall to repair it.");
    } else if (!hostHint.empty()) {
        Hint(text, hostHintTone, hostHint);
    } else if (installed && ownVersion > snapshot.installedVersion) {
        Hint(text, Tone::Amber,
             L"This file is version " + VersionText(ownVersion) +
                 L", newer than the installed camera. Press Update to install it.");
    }

    // The icon in the title bar: what the tray icon shows.
    text.icon = DescribeForTray(snapshot).icon;
    return text;
}

TrayText DescribeForTray(const GuestSnapshot& snapshot) {
    const auto say = [](Tone icon, const wchar_t* tip, const wchar_t* menu) {
        return TrayText{icon, std::wstring(L"Camera Tunnel (VM): ") + tip, menu};
    };
    if (!snapshot.checked) return say(Tone::Grey, L"checking", L"Checking…");
    if (snapshot.camera == CameraState::Incomplete) {
        return say(Tone::Red, L"the camera is not completely installed",
                   L"The camera is not completely installed");
    }
    if (snapshot.camera != CameraState::Installed) {
        return say(Tone::Red, L"the camera is not installed", L"The camera is not installed");
    }
    switch (snapshot.answer) {
        case StatusAnswer::NotRunning:
            return say(Tone::Red, L"the host program is not running",
                       L"The host program is not running");
        case StatusAnswer::NoReply:
            return say(Tone::Red, L"the host program does not answer",
                       L"The host program does not answer");
        case StatusAnswer::DifferentVersion:
            return say(Tone::Amber, L"the host program is a different version",
                       L"The host program is a different version");
        case StatusAnswer::Ok:
            break;
    }
    switch (StateOf(snapshot)) {
        case HostState::Live: {
            const std::wstring figures = SizeAndRate(snapshot.host);
            return TrayText{Tone::Green, L"Camera Tunnel (VM): live, " + figures,
                            L"Live: " + figures};
        }
        case HostState::Paused:
            return say(Tone::Amber, L"paused on the host", L"Paused on the host");
        case HostState::CameraProblem:
            return say(Tone::Red, L"the host cannot open its camera",
                       L"The host cannot open its camera");
        case HostState::Ready:
        default:
            return say(Tone::Grey, L"ready", L"Ready");
    }
}

}  // namespace cameratunnel

using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;
using Windows.UI;

namespace CameraTunnel.Panel;

/// <summary>
/// The panel: a small window above the tray icon that shows what the host
/// program is doing and changes its settings. It keeps no state of its own;
/// everything shown comes from the host program over the control pipe, asked
/// for twice a second while the panel is open. It closes on Esc and when it
/// loses the focus.
/// </summary>
public sealed partial class MainWindow : Window
{
    private const double PanelWidth = 360;          // device-independent pixels
    private const double EdgeMargin = 12;
    private const int CameraListEveryTicks = 10;    // the camera list is read again every 5 s
    private const int CloseWaitMs = 6000;           // longest a closed panel waits for a command to get through
    private static readonly TimeSpan NoticeTime = TimeSpan.FromSeconds(6);

    private readonly IntPtr hwnd_;
    private readonly DispatcherQueueTimer timer_;
    private readonly SemaphoreSlim exchange_ = new(1, 1);   // one pipe exchange at a time
    private readonly bool stayOpen_;                // --stay: do not close on losing the focus (for screenshots)
    private RegisteredWaitHandle? activateWait_;
    private POINT anchor_;                          // where the pointer was when the panel started
    private bool applying_;                         // controls are being set from the status, not by the user
    private bool closing_;                          // no more polls; the window is on its way out
    private bool finished_;                         // the window may really close now
    private int pendingCommands_;                   // things the user asked for that are not through yet
    private TaskCompletionSource? commandsDone_;
    private string? notice_;                        // a message about something that went wrong
    private DateTime noticeUntil_;
    private bool wasActive_;
    private bool paused_;
    private bool camerasDue_ = true;                // the camera list is to be read with the next poll
    private string camera_ = "";
    private string tone_ = "grey";
    private int failures_;
    private int ticks_;

    public MainWindow()
    {
        InitializeComponent();
        stayOpen_ = Environment.GetCommandLineArgs().Contains("--stay");
        hwnd_ = WinRT.Interop.WindowNative.GetWindowHandle(this);
        GetCursorPos(out anchor_);

        // A flyout, not an ordinary window: no title bar, fixed size, above
        // other windows, and not in the taskbar or Alt+Tab.
        if (AppWindow.Presenter is OverlappedPresenter presenter)
        {
            presenter.IsResizable = false;
            presenter.IsMaximizable = false;
            presenter.IsMinimizable = false;
            presenter.IsAlwaysOnTop = true;
            presenter.SetBorderAndTitleBar(hasBorder: true, hasTitleBar: false);
        }
        AppWindow.IsShownInSwitchers = false;

        Activated += OnActivated;
        Closed += OnClosed;
        Root.Loaded += (_, _) => Place();
        Root.ActualThemeChanged += (_, _) => PaintBadge();

        timer_ = DispatcherQueue.CreateTimer();
        timer_.Interval = TimeSpan.FromMilliseconds(500);
        timer_.Tick += OnTick;

        // A second start of the panel asks this one to come to the front.
        if (Program.ActivateRequested is { } requested)
        {
            activateWait_ = ThreadPool.RegisterWaitForSingleObject(
                requested, (_, _) => DispatcherQueue.TryEnqueue(BringToFront), null, Timeout.Infinite,
                executeOnlyOnce: false);
        }
    }

    /// <summary>Reads the status once, so the window opens showing the real state, then shows it.</summary>
    public async Task ShowAsync()
    {
        await ExchangeAsync("cameras", wait: true);
        if (closing_) return;   // asked to close while the first answer was on its way
        Place();
        Activate();
        SetForegroundWindow(hwnd_);
        timer_.Start();
    }

    // ---- window ----------------------------------------------------------

    /// <summary>
    /// Sizes the window to its content and puts it in the corner of the screen
    /// nearest to where the tray icon was clicked.
    /// </summary>
    private void Place()
    {
        if (closing_) return;
        IntPtr monitor = MonitorFromPoint(anchor_, MonitorDefaultToNearest);
        double scale = GetDpiForMonitor(monitor, 0, out uint dpi, out _) == 0 && dpi > 0 ? dpi / 96.0 : 1.0;
        RectInt32 work = DisplayArea.GetFromPoint(new PointInt32(anchor_.X, anchor_.Y), DisplayAreaFallback.Nearest).WorkArea;

        // The height the content wants at the panel's width, asked for with no
        // limit on the height. (The height the content has cannot be used: it
        // is never more than the window's, so the window could only shrink.)
        Root.Measure(new Windows.Foundation.Size(PanelWidth, double.PositiveInfinity));
        double contentHeight = Root.DesiredSize.Height;
        if (contentHeight <= 0) return;

        var size = new SizeInt32((int)Math.Ceiling(PanelWidth * scale), (int)Math.Ceiling(contentHeight * scale));
        if (AppWindow.ClientSize.Width != size.Width || AppWindow.ClientSize.Height != size.Height)
        {
            AppWindow.ResizeClient(size);
        }
        SizeInt32 outer = AppWindow.Size;   // with the border
        int margin = (int)Math.Round(EdgeMargin * scale);
        bool left = anchor_.X < work.X + work.Width / 2;
        bool top = anchor_.Y < work.Y + work.Height / 2;
        var corner = new PointInt32(
            left ? work.X + margin : work.X + work.Width - outer.Width - margin,
            top ? work.Y + margin : work.Y + work.Height - outer.Height - margin);
        if (AppWindow.Position.X != corner.X || AppWindow.Position.Y != corner.Y) AppWindow.Move(corner);
    }

    private void BringToFront()
    {
        if (closing_) return;
        Activate();
        SetForegroundWindow(hwnd_);
    }

    private void OnActivated(object sender, WindowActivatedEventArgs args)
    {
        if (args.WindowActivationState != WindowActivationState.Deactivated)
        {
            wasActive_ = true;
        }
        else if (wasActive_ && !stayOpen_)
        {
            ClosePanel();   // the user clicked somewhere else
        }
    }

    private void OnEscape(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        if (CameraBox.IsDropDownOpen) return;   // Esc closes the list first
        args.Handled = true;
        ClosePanel();
    }

    private void OnClosed(object sender, WindowEventArgs args)
    {
        if (finished_) return;   // the Close() at the end of ClosePanel
        if (pendingCommands_ == 0)
        {
            Shutdown();          // asked to close from outside, and nothing to wait for
            finished_ = true;
            return;
        }
        args.Handled = true;     // not yet: ClosePanel closes it when the command is through
        ClosePanel();
    }

    /// <summary>
    /// Closes the panel. Something the user just asked for (Pause, above all)
    /// may not have reached the host program yet; the window disappears at
    /// once, but the program only ends when that is through.
    /// </summary>
    private async void ClosePanel()
    {
        if (closing_) return;
        Shutdown();
        if (pendingCommands_ > 0)
        {
            AppWindow.Hide();
            commandsDone_ = new TaskCompletionSource();
            await Task.WhenAny(commandsDone_.Task, Task.Delay(CloseWaitMs));
            if (finished_) return;   // closed from outside in the meantime
        }
        finished_ = true;
        Close();
    }

    private void Shutdown()
    {
        if (closing_) return;
        closing_ = true;
        timer_.Stop();
        activateWait_?.Unregister(null);
        activateWait_ = null;
        Program.ReleaseInstance();   // the next panel may start while this one finishes closing
    }

    // ---- talking to the host program --------------------------------------

    private async void OnTick(DispatcherQueueTimer sender, object args)
    {
        // The list stays due until a reply with it has been shown, so a poll
        // that was skipped, or failed, is made up for by the next one.
        if (++ticks_ % CameraListEveryTicks == 0) camerasDue_ = true;
        bool cameras = camerasDue_ && !CameraBox.IsDropDownOpen;
        await ExchangeAsync(cameras ? "cameras" : "get", wait: false);
    }

    /// <summary>
    /// Sends one command and shows the status that comes back. A status poll
    /// (wait false) is skipped while another exchange is running; something
    /// the user asked for (wait true) takes its turn.
    /// </summary>
    private async Task ExchangeAsync(string command, bool wait)
    {
        if (wait)
        {
            // Sent even if the panel closes in the meantime (see ClosePanel).
            pendingCommands_++;
            notice_ = null;   // an older message is about something else
            await exchange_.WaitAsync();
        }
        else if (closing_ || !exchange_.Wait(0))
        {
            return;
        }
        try
        {
            IReadOnlyDictionary<string, string>? reply = await PipeClient.SendAsync(command);
            if (closing_) return;
            if (reply is not null)
            {
                failures_ = 0;
                HostStatus status = HostStatus.Parse(reply);
                Apply(status);
                if (wait && status.Error is { } error) Notice(Explain(error));
            }
            else if (++failures_ >= 2 || !wasActive_)
            {
                // One missed poll can just mean the host program was busy
                // (pausing waits for the camera to close); two in a row, or
                // none at all when the panel opens, means it is not running.
                ShowNotRunning();
            }
        }
        finally
        {
            exchange_.Release();
            if (wait && --pendingCommands_ == 0) commandsDone_?.TrySetResult();
        }
    }

    /// <summary>What the host program said when it refused something, in the panel's words.</summary>
    private static string Explain(string error) => error switch
    {
        "the sign-in entry could not be changed" => "Start at sign-in could not be changed.",
        "there is no camera with that name" => "That camera is not there any more.",
        _ => "That did not work. See the log for details.",
    };

    /// <summary>
    /// Shows a message about something that went wrong, in the small line. It
    /// stays through the status polls for a few seconds, or until the user
    /// does the next thing.
    /// </summary>
    private void Notice(string text)
    {
        notice_ = text;
        noticeUntil_ = DateTime.UtcNow + NoticeTime;
        Sub.Text = text;
        Place();
    }

    /// <summary>The message that is still showing, or else the ordinary small line.</summary>
    private string NoticeOr(string ordinary)
    {
        if (notice_ is null) return ordinary;
        if (DateTime.UtcNow < noticeUntil_) return notice_;
        notice_ = null;
        return ordinary;
    }

    // ---- showing the status ------------------------------------------------
    // The wording is the one signed off in docs/mockups/ui.html. Added since:
    // the lines for a stream that has just ended, and for a pause while the
    // camera has not closed yet.

    private void Apply(HostStatus status)
    {
        applying_ = true;
        try
        {
            paused_ = status.Paused;
            camera_ = status.Camera;
            Controls.Visibility = Visibility.Visible;
            StartButton.Visibility = Visibility.Collapsed;

            switch (status.State)
            {
                case "live" when status.Recent:
                    // Kept green for a few seconds after every stream, so
                    // that a short use of the camera cannot go unseen.
                    SetBadge("green", "Just used");
                    Line.Text = "The VM used the camera a moment ago.";
                    Sub.Text = NoticeOr("The camera is closed again.");
                    break;
                case "live" when status.Paused:
                    // Paused, but the camera's driver has not let go of it yet.
                    SetBadge("green", "Live");
                    Line.Text = "Pausing. The camera has not closed yet.";
                    Sub.Text = NoticeOr("Nothing is sent to the VM. The camera closes as soon as its driver answers.");
                    break;
                case "live":
                    SetBadge("green", "Live");
                    Line.Text = status.Fps > 0
                        ? $"Sending {status.Width}x{status.Height} at {status.Fps} fps to the VM."
                        : $"Sending {status.Width}x{status.Height} to the VM.";
                    Sub.Text = NoticeOr($"Camera delivers {status.CameraWidth}x{status.CameraHeight}. " +
                                        $"Live for {Duration(status.LiveSeconds)}.");
                    break;
                case "paused":
                    SetBadge("amber", "Paused");
                    Line.Text = "Paused. The camera is off.";
                    Sub.Text = NoticeOr("Apps in the VM see a dark picture until you resume.");
                    break;
                case "problem":
                    SetBadge("red", "Problem");
                    Line.Text = $"Cannot open \u201C{status.Camera}\u201D.";
                    Sub.Text = NoticeOr((status.Camera.Contains("NVIDIA Broadcast", StringComparison.Ordinal)
                                            ? "Is NVIDIA Broadcast running?"
                                            : "Is it connected, and not in use by another app?") +
                                        " Retrying every second.");
                    break;
                default:
                    SetBadge("blue", "Ready");
                    Line.Text = "Waiting for the VM to use the camera.";
                    Sub.Text = NoticeOr("");
                    break;
            }

            PauseButton.Content = paused_ ? "Resume" : "Pause";
            PauseButton.Style = (Style)Application.Current.Resources[paused_ ? "AccentButtonStyle" : "DefaultButtonStyle"];
            AutostartSwitch.IsOn = status.Autostart;
            AutostartState.Text = status.Autostart ? "On" : "Off";
            NotifySwitch.IsOn = status.Notifications;
            NotifyState.Text = status.Notifications ? "On" : "Off";

            // The list is left alone while it is open, so it does not jump under the pointer.
            if (!CameraBox.IsDropDownOpen)
            {
                if (status.Cameras is not null)
                {
                    SetCameraList(status.Cameras);
                    camerasDue_ = false;
                }
                if (camera_.Length > 0 && !CameraBox.Items.Contains(camera_))
                {
                    CameraBox.Items.Add(camera_);   // chosen earlier, not connected now: still shown
                }
                if (!Equals(CameraBox.SelectedItem, camera_)) CameraBox.SelectedItem = camera_;
            }
        }
        finally
        {
            applying_ = false;
        }
        Place();   // the wording, and so the height, may have changed
    }

    private void SetCameraList(IReadOnlyList<string> cameras)
    {
        if (CameraBox.Items.Count == cameras.Count && CameraBox.Items.Cast<string>().SequenceEqual(cameras)) return;
        CameraBox.Items.Clear();
        foreach (string name in cameras) CameraBox.Items.Add(name);
    }

    private void ShowNotRunning()
    {
        SetBadge("red", "Not running");
        Line.Text = "Camera Tunnel is not running.";
        Sub.Text = NoticeOr("The VM camera shows a dark picture until it is started.");
        Controls.Visibility = Visibility.Collapsed;
        StartButton.Visibility = Visibility.Visible;
        camerasDue_ = true;   // read the list as soon as the host program answers again
        Place();
    }

    private void SetBadge(string tone, string text)
    {
        tone_ = tone;
        BadgeText.Text = text;
        PaintBadge();
    }

    private void PaintBadge()
    {
        bool dark = Root.ActualTheme == ElementTheme.Dark;
        (string text, string fill, string dot) = tone_ switch
        {
            "green" => (dark ? "#6ccb5f" : "#0f7b0f", dark ? "#2a3b22" : "#dff6dd", "#2db84d"),
            "amber" => (dark ? "#fce100" : "#8a5300", dark ? "#433519" : "#fff4ce", "#f5a300"),
            "red" => (dark ? "#ff99a4" : "#c42b1c", dark ? "#442726" : "#fde7e9", "#e5484d"),
            "blue" => (dark ? "#60cdff" : "#005fb8", dark ? "#17324a" : "#dcebfb", "#2b88f0"),
            _ => (dark ? "#c8c8c8" : "#5c5c5c", dark ? "#17ffffff" : "#12000000", "#8a8a8a"),
        };
        BadgeText.Foreground = new SolidColorBrush(Hex(text));
        Badge.Background = new SolidColorBrush(Hex(fill));
        BadgeDot.Fill = new SolidColorBrush(Hex(dot));
    }

    private static Color Hex(string value)
    {
        uint argb = Convert.ToUInt32(value.TrimStart('#'), 16);
        if (value.Length <= 7) argb |= 0xFF000000;
        return Color.FromArgb((byte)(argb >> 24), (byte)(argb >> 16), (byte)(argb >> 8), (byte)argb);
    }

    private static string Duration(int seconds) =>
        seconds < 60 ? $"{seconds} s"
        : seconds < 3600 ? $"{seconds / 60} min"
        : $"{seconds / 3600} h {seconds % 3600 / 60} min";

    // ---- what the user does -------------------------------------------------

    private async void OnPauseClicked(object sender, RoutedEventArgs e) =>
        await ExchangeAsync(paused_ ? "pause 0" : "pause 1", wait: true);

    private async void OnAutostartToggled(object sender, RoutedEventArgs e)
    {
        if (!applying_) await ExchangeAsync(AutostartSwitch.IsOn ? "autostart 1" : "autostart 0", wait: true);
    }

    private async void OnNotifyToggled(object sender, RoutedEventArgs e)
    {
        if (!applying_) await ExchangeAsync(NotifySwitch.IsOn ? "notify 1" : "notify 0", wait: true);
    }

    private async void OnCameraChosen(object sender, SelectionChangedEventArgs e)
    {
        // Only a name out of the list the host program sent is ever sent back.
        if (applying_ || CameraBox.SelectedItem is not string name || name == camera_) return;
        await ExchangeAsync("camera " + name, wait: true);
    }

    private void OnOpenLogClicked(object sender, RoutedEventArgs e)
    {
        // The host program's log, at the place it always writes it.
        string path = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                                   "CameraTunnel", "host.log");
        notice_ = null;
        if (!File.Exists(path))
        {
            Notice("There is no log yet.");
            return;
        }
        try
        {
            using Process? viewer = Process.Start(new ProcessStartInfo(path) { UseShellExecute = true });
        }
        catch (Exception error) when (error is Win32Exception or InvalidOperationException)
        {
            Notice("The log could not be opened.");
        }
    }

    private void OnStartClicked(object sender, RoutedEventArgs e)
    {
        // The host program is one folder up from the panel, in the build
        // folder and when installed alike. Started by its full path only.
        notice_ = null;
        string path = HostProgram.FilePath;
        if (!File.Exists(path))
        {
            Notice("The host program was not found next to the panel.");
            return;
        }
        try
        {
            // "--run": with no switch the installed copy would open a second panel.
            using Process? host = Process.Start(new ProcessStartInfo(path)
            {
                Arguments = "--run",
                UseShellExecute = false,
                WorkingDirectory = Path.GetDirectoryName(path)!,
            });
            failures_ = 0;   // the next polls show it as soon as it answers
        }
        catch (Exception error) when (error is Win32Exception or InvalidOperationException)
        {
            Notice("Camera Tunnel could not be started.");
        }
    }

    // ---- Windows calls --------------------------------------------------------

    private const uint MonitorDefaultToNearest = 2;

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT
    {
        public int X;
        public int Y;
    }

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetCursorPos(out POINT point);

    [DllImport("user32.dll")]
    private static extern IntPtr MonitorFromPoint(POINT point, uint flags);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetForegroundWindow(IntPtr window);

    [DllImport("shcore.dll")]
    private static extern int GetDpiForMonitor(IntPtr monitor, int dpiType, out uint dpiX, out uint dpiY);
}

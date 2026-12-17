using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;

namespace CameraTunnel.Panel;

/// <summary>
/// Start of the panel. Only one panel runs at a time: a second start asks the
/// first to come to the front and exits.
/// </summary>
internal static class Program
{
    // "Local\" names belong to the signed-in user's session. The host program
    // looks for the first one to tell whether a panel is open (host/tray.cpp).
    private const string InstanceMutexName = @"Local\CameraTunnelPanel";
    private const string ActivateEventName = @"Local\CameraTunnelPanelActivate";

    private static Mutex? instance_;
    private static bool ownsInstance_;

    /// <summary>Set while this panel is the one instance; signalled by a second start.</summary>
    internal static EventWaitHandle? ActivateRequested { get; private set; }

    [STAThread]
    private static void Main()
    {
        instance_ = new Mutex(initiallyOwned: false, InstanceMutexName);
        ownsInstance_ = TryOwnInstance(0);
        if (!ownsInstance_)
        {
            if (EventWaitHandle.TryOpenExisting(ActivateEventName, out EventWaitHandle? running))
            {
                // A panel is open. Whoever started this program gave it the
                // right to come to the front; that right is handed on, or the
                // open panel would be refused when it tries. Handed to the
                // open panel only, not to every program there is.
                using (Process self = Process.GetCurrentProcess())
                {
                    foreach (Process other in Process.GetProcessesByName(self.ProcessName))
                    {
                        using (other)
                        {
                            if (other.Id != self.Id && other.SessionId == self.SessionId)
                            {
                                AllowSetForegroundWindow(other.Id);
                            }
                        }
                    }
                }
                running.Set();
                running.Dispose();
                return;
            }
            // The name is held but nobody is listening: that panel is on its
            // way out, and gives the name up at once (see ReleaseInstance).
            ownsInstance_ = TryOwnInstance(1500);
            if (!ownsInstance_) return;
        }
        ActivateRequested = new EventWaitHandle(false, EventResetMode.AutoReset, ActivateEventName);

        WinRT.ComWrappersSupport.InitializeComWrappers();
        Application.Start(parameters =>
        {
            SynchronizationContext.SetSynchronizationContext(
                new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread()));
            var app = new App();
        });
        ReleaseInstance();
    }

    private static bool TryOwnInstance(int waitMs)
    {
        try
        {
            return instance_!.WaitOne(waitMs);
        }
        catch (AbandonedMutexException)
        {
            return true;   // the previous panel ended without releasing it
        }
    }

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool AllowSetForegroundWindow(int processId);

    /// <summary>
    /// Lets the next panel start while this one is still shutting down. Must
    /// be called on the thread that ran Main, which is the window's thread.
    /// </summary>
    internal static void ReleaseInstance()
    {
        if (!ownsInstance_ || instance_ is null) return;
        ownsInstance_ = false;
        ActivateRequested?.Dispose();
        ActivateRequested = null;
        instance_.ReleaseMutex();
    }
}

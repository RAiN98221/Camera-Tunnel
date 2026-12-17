using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Pipes;
using System.Security.Principal;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace CameraTunnel.Panel;

/// <summary>
/// Talks to the running host program over its control pipe. The format is
/// described at the top of host/control.h: one command line out, "key=value"
/// lines back, ended by an empty line.
/// </summary>
internal static class PipeClient
{
    private const string PipeName = "CameraTunnelHost";
    private const int MaxReplyChars = 32 * 1024;

    // Long enough for a pause, which waits up to three seconds for the camera to close.
    private static readonly TimeSpan ExchangeTimeout = TimeSpan.FromSeconds(5);
    private const int ConnectTimeoutMs = 400;

    /// <summary>
    /// Sends one command. Returns the reply, or null when the host program is
    /// not running or the exchange did not complete.
    /// </summary>
    public static async Task<IReadOnlyDictionary<string, string>?> SendAsync(string command)
    {
        using var timeout = new CancellationTokenSource(ExchangeTimeout);
        try
        {
            // CurrentUserOnly makes the connection fail unless the pipe was
            // created by the signed-in user, so a pipe with this name made by
            // another account is never sent anything or believed.
            // Identification: the other end may see who we are, never act as us.
            await using var pipe = new NamedPipeClientStream(
                ".", PipeName, PipeDirection.InOut,
                PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly,
                TokenImpersonationLevel.Identification);
            await pipe.ConnectAsync(ConnectTimeoutMs, timeout.Token);

            // The owner is the signed-in user; that still leaves any other
            // program of theirs that took the pipe's name first. Nothing is
            // sent to, or believed from, anything but the host program.
            if (!HostProgram.Serves(pipe)) return null;

            byte[] request = Encoding.UTF8.GetBytes(command + "\n");
            await pipe.WriteAsync(request, timeout.Token);
            await pipe.FlushAsync(timeout.Token);

            var strictUtf8 = new UTF8Encoding(encoderShouldEmitUTF8Identifier: false, throwOnInvalidBytes: true);
            using var reader = new StreamReader(pipe, strictUtf8, detectEncodingFromByteOrderMarks: false,
                                                bufferSize: 1024, leaveOpen: true);
            var reply = new Dictionary<string, string>(StringComparer.Ordinal);
            int total = 0;
            while (true)
            {
                string? line = await reader.ReadLineAsync(timeout.Token);
                if (line is null) return null;   // closed before the empty line: not a whole reply
                if (line.Length == 0) return reply;
                total += line.Length;
                int equals = line.IndexOf('=');
                if (total > MaxReplyChars || equals <= 0) return null;
                reply[line[..equals]] = line[(equals + 1)..];
            }
        }
        catch (Exception e) when (e is IOException or TimeoutException or OperationCanceledException
                                      or UnauthorizedAccessException or DecoderFallbackException
                                      or ObjectDisposedException or InvalidOperationException)
        {
            return null;
        }
    }
}

using System;
using System.Collections.Generic;
using System.IO;
using System.Threading;

// Ordinary records stay in pipe order on the plugin STA. RPC completions wake
// their caller directly, even if a world snapshot arrives ahead of the reply.
internal sealed class DecalPipeInput : TextReader
{
    const int NormalCapacity = 512;
    const int ReadAheadBudget = 4 * 1024 * 1024;
    readonly Queue<string> pending = new Queue<string>();
    int bufferedChars;
    bool ended, awaitingReply, closed;
    [ThreadStatic] static DecalPipeInput dispatchInput;

    internal DecalPipeInput(TextReader source)
    {
        dispatchInput = this;
        new Thread(() => ReadPipe(source)) { IsBackground = true }.Start();
    }

    void ReadPipe(TextReader source)
    {
        try
        {
            string line;
            while ((line = source.ReadLine()) != null)
            {
                if (Legacy.TankGeometry.TryReceive(line) || SharedPlugins.TryReceiveResult(line)) continue;
                lock (pending)
                {
                    while (!closed && pending.Count >= NormalCapacity && (!awaitingReply || bufferedChars >= ReadAheadBudget))
                        Monitor.Wait(pending);
                    if (closed) return;
                    pending.Enqueue(line);
                    bufferedChars += line.Length + 32; // Include per-record overhead for short lines.
                    Monitor.PulseAll(pending);
                }
            }
        }
        catch (IOException) { }
        finally { lock (pending) { ended = true; Monitor.PulseAll(pending); } }
    }

    internal static bool WaitForReply(ManualResetEventSlim reply, int milliseconds)
    {
        var input = dispatchInput;
        if (input == null || reply.IsSet) return reply.Wait(milliseconds);
        lock (input.pending)
        {
            input.awaitingReply = true;
            Monitor.PulseAll(input.pending);
        }
        try { return reply.Wait(milliseconds); }
        finally { lock (input.pending) input.awaitingReply = false; }
    }

    internal string Take(bool wait)
    {
        lock (pending)
        {
            while (wait && pending.Count == 0 && !ended && !closed) Monitor.Wait(pending);
            if (pending.Count == 0) return null;
            var line = pending.Dequeue();
            bufferedChars -= line.Length + 32;
            Monitor.PulseAll(pending);
            return line;
        }
    }

    public override string ReadLine() { return Take(true); }
    internal bool IsCompleted { get { lock (pending) return ended && pending.Count == 0; } }
    protected override void Dispose(bool disposing)
    {
        if (dispatchInput == this) dispatchInput = null;
        lock (pending) { closed = true; Monitor.PulseAll(pending); }
        base.Dispose(disposing);
    }
}

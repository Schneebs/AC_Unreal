using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using Decal.Adapter;

namespace FacilityArt
{
    [FriendlyName("Facility Hub art test")]
    public sealed class Plugin : PluginBase
    {
        private static readonly Guid DeviceInterface = new Guid("D0223B96-BF7A-43FD-92BD-A43B0D82B9EB");
        private string testDirectory;
        private bool waiting;
        private DateTime retryUntil;

        [DllImport("FacilityArt.Render.dll", CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
        private static extern int FacilityArtAttachDevice(IntPtr device);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern uint GetPrivateProfileInt(string section, string key, int fallback, string file);

        protected override void Startup()
        {
            // Decal discovers plugins centrally. Only the client next to this assembly opts in.
            string installedAt = Path.GetDirectoryName(new Uri(typeof(Plugin).Assembly.CodeBase).LocalPath);
            string client = Process.GetCurrentProcess().MainModule.FileName;
            if (!String.Equals(Path.GetDirectoryName(client), installedAt, StringComparison.OrdinalIgnoreCase) ||
                !String.Equals(Path.GetFileName(client), "acclient.exe", StringComparison.OrdinalIgnoreCase))
                return;

            string modeFile = Path.Combine(installedAt, @"TT\FacilityWall\mod.ini");
            if (GetPrivateProfileInt("Mod", "Enabled", 0, modeFile) != 1)
                return;

            testDirectory = installedAt;
            Log("Decal started. Waiting for character login.");
            Core.CharacterFilter.LoginComplete += OnLogin;
            if (Core.CharacterFilter.LoginStatus == 3)
                OnLogin(this, EventArgs.Empty);
        }

        private void OnLogin(object sender, EventArgs args)
        {
            if (waiting) return;
            waiting = true;
            retryUntil = DateTime.UtcNow.AddSeconds(15);
            Core.RenderFrame += OnFrame;
        }

        private void OnFrame(object sender, EventArgs args)
        {
            IntPtr unknown = IntPtr.Zero;
            IntPtr device = IntPtr.Zero;
            try
            {
                Guid iid = DeviceInterface;
                object renderDevice = Core.Decal.Underlying.GetD3DDevice(ref iid);
                if (renderDevice == null && DateTime.UtcNow < retryUntil) return;
                if (renderDevice == null) throw new InvalidOperationException("Decal did not supply a graphics device.");
                unknown = Marshal.GetIUnknownForObject(renderDevice);
                Marshal.ThrowExceptionForHR(Marshal.QueryInterface(unknown, ref iid, out device));
                int result = FacilityArtAttachDevice(device);
                Log(result == 1 ? "Texture matching active on Decal's device." : "Texture matching unavailable on this device.");
            }
            catch (Exception ex) { Log(ex.Message); }
            finally
            {
                if (device != IntPtr.Zero) Marshal.Release(device);
                if (unknown != IntPtr.Zero) Marshal.Release(unknown);
            }
            Core.RenderFrame -= OnFrame;
            waiting = false;
        }

        protected override void Shutdown()
        {
            if (testDirectory == null) return;
            Core.CharacterFilter.LoginComplete -= OnLogin;
            if (waiting) Core.RenderFrame -= OnFrame;
            waiting = false;
        }

        private void Log(string message)
        {
            try { File.AppendAllText(Path.Combine(testDirectory, "FacilityArt.log"),
                DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + " " + message + Environment.NewLine); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
    }
}

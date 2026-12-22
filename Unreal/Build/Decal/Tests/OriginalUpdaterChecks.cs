using System;
using System.Collections;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Text;
using System.Threading.Tasks;
using Decal.Adapter.Wrappers;
using Mono.Cecil;

class OriginalUpdaterChecks
{
    const BindingFlags Hidden=BindingFlags.NonPublic|BindingFlags.Static;
    static void Report(string message,Color color){Console.WriteLine(message);}

    // Exercise only DisplayBox with the host's managed equivalents of the retail
    // interfaces. The filter entry point starts an installer and is outside this probe.
    static void CheckDisplay(string path)
    {
        var host=typeof(NetServiceHost).Assembly;
        using(var module=ModuleDefinition.ReadModule(path))
        using(var memory=new MemoryStream())
        {
            var adapter=module.AssemblyReferences.Single(r=>r.Name=="Decal.Adapter");
            foreach(var method in module.GetMemberReferences().OfType<MethodReference>())
            {
                if(method.FullName=="System.Int32 System.Runtime.InteropServices.Marshal::ReleaseComObject(System.Object)")
                    method.DeclaringType=new TypeReference("Legacy","Interop",module,adapter);
                if(method.Name==".ctor" && method.DeclaringType.Namespace=="Decal.Interop.Render" &&
                    method.Parameters.Count==2 && method.Parameters[1].ParameterType.MetadataType==MetadataType.UIntPtr)
                    method.Parameters[1].ParameterType=module.TypeSystem.IntPtr;
            }
            foreach(var reference in module.AssemblyReferences.Where(r=>r==adapter ||
                r.Name=="Decal.Interop.Core" || r.Name=="Decal.Interop.Render"))
            {
                reference.Name=host.GetName().Name;
                reference.Version=host.GetName().Version;
                reference.Attributes=0;
                reference.PublicKeyToken=new byte[0];
            }
            module.Write(memory);
            var image=Assembly.Load(memory.ToArray());
            var display=image.GetType("VirindiAutomaticUpdatesFilter.DisplayBox",true);
            image.GetType("VirindiAutomaticUpdatesFilter.FilterCore").GetField("MyHost",Hidden).SetValue(null,new NetServiceHost());
            var active=(IDictionary)typeof(Hud).GetField("Active",Hidden).GetValue(null);
            display.GetMethod("Start").Invoke(null,null);
            try
            {
                display.GetMethod("AddText",new[]{typeof(string),typeof(Color)}).Invoke(null,new object[]{"Local update check",Color.Lime});
                var hud=active.Values.Cast<Hud>().Single();
                if(hud.Region!=new Rectangle(461,145,324,387))throw new Exception("The original update HUD has incorrect bounds");
                var bitmap=(Bitmap)typeof(HudRenderTarget).GetField("Surface",BindingFlags.NonPublic|BindingFlags.Instance).GetValue(hud);
                bool textVisible=false;
                for(int y=0;y<bitmap.Height && !textVisible;y++)
                    for(int x=0;x<bitmap.Width;x++)
                    {
                        var p=bitmap.GetPixel(x,y);
                        if(p.G>120 && p.G>p.R+36 && p.G>p.B+36){textVisible=true;break;}
                    }
                if(!textVisible)throw new Exception("The original HUD did not draw the status text");
                typeof(HudRenderTarget).GetMethod("ReceiveArt",Hidden).Invoke(null,new object[]{new[]{
                    "HUDART","100688171","1","1",Convert.ToBase64String(new byte[]{0,0,255,255})}});
                var refreshed=active.Values.Cast<Hud>().Single();
                var surface=(Bitmap)typeof(HudRenderTarget).GetField("Surface",BindingFlags.NonPublic|BindingFlags.Instance).GetValue(refreshed);
                if(surface.GetPixel(2,15).ToArgb()!=Color.Red.ToArgb())throw new Exception("Late DAT border tile was lost");
            }
            finally{display.GetMethod("Stop").Invoke(null,null);}
            if(active.Count!=0)throw new Exception("The original update HUD survived Stop");
        }
    }

    sealed class FixtureRequest : IWebRequestCreate
    {
        readonly Uri address;
        internal FixtureRequest(int port){address=new Uri("http://127.0.0.1:"+port+"/manifest");}
        public WebRequest Create(Uri original)
        {
            var request=WebRequest.CreateHttp(address);
            request.Proxy=null;
            request.Timeout=4000;
            return request;
        }
    }

    // Redirect the two original manifest URIs inside this test process only.
    static void CheckManifest(Type functions)
    {
        var id=new Guid("b6527586-06ac-482f-b78d-cd77889e8c26");
        string xml="<updates Version=\"0.0.0.0\"><update Name=\"Local fixture\" GUID=\""+id+
            "\" SourceURL=\"http://127.0.0.1/unused\" Version=\"1.2.3.4\" Signature=\"\" ItemType=\"1\"/></updates>";
        var listener=new TcpListener(IPAddress.Loopback,0);
        listener.Start();
        try
        {
            var log=functions.GetEvent("LogMessage");
            log.AddEventHandler(null,Delegate.CreateDelegate(log.EventHandlerType,typeof(OriginalUpdaterChecks).GetMethod("Report",Hidden)));
            var fixture=new FixtureRequest(((IPEndPoint)listener.LocalEndpoint).Port);
            foreach(string mirror in new[]{"www.virindi.net","auth2.virindi.net"})
                if(!WebRequest.RegisterPrefix("http://"+mirror+"/plugins/updates/updatelist.php",fixture))
                    throw new Exception("Could not bind the offline fixture");
            var serve=Task.Run(delegate {
                using(var client=listener.AcceptTcpClient())
                using(var stream=client.GetStream())
                using(var reader=new StreamReader(stream,Encoding.ASCII,false,1024,true))
                {
                    client.ReceiveTimeout=5000;
                    string line;
                    do{line=reader.ReadLine();}while(!String.IsNullOrEmpty(line));
                    var response=Encoding.ASCII.GetBytes("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+
                        Encoding.ASCII.GetByteCount(xml)+"\r\n\r\n"+xml);
                    stream.Write(response,0,response.Length);
                }
            });
            var entries=(IDictionary)functions.GetMethod("GetUpdateList").Invoke(null,null);
            if(!serve.Wait(5000) || entries.Count!=1 || !entries.Contains(id))throw new Exception("Original manifest read failed");
            var entry=entries[id];
            if(!Equals(entry.GetType().GetField("Version").GetValue(entry),new Version(1,2,3,4)))
                throw new Exception("Incorrect update version");
        }
        finally{listener.Stop();}
        using(var data=new MemoryStream(new byte[]{1,2,3}))
            if((bool)functions.GetMethod("SignatureValid",Hidden).Invoke(null,new object[]{data,Convert.ToBase64String(new byte[128])}))
                throw new Exception("Original updater accepted an unsigned archive");
    }

    [STAThread]
    static int Main(string[] args)
    {
        var file=Path.GetFullPath(args[0]);
        CheckManifest(Assembly.LoadFrom(file).GetType("VirindiAutomaticUpdatesFilter.UpdateFuncs",true));
        CheckDisplay(file);
        Console.WriteLine("Original updater parsed the local manifest, rejected an invalid signature and drew and closed its HUD.");
        return 0;
    }
}

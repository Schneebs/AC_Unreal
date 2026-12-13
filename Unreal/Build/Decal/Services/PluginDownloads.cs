using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.Cache;
using System.Security.Cryptography;
using System.Threading;
using System.Threading.Tasks;
using Mono.Cecil;
using Mono.Cecil.Cil;

namespace Legacy
{
    // Compatibility for two retired/unavailable update services. The original
    // plugins still parse their data and run their own completion callbacks.
    public static class PluginDownloads
    {
        // Preserved ACMaps data, pinned to its publication commit and SHA-256.
        // https://github.com/kaldorgreybear/AsheronsCall-VTGoArrow
        internal const string MapArchiveUrl="https://raw.githubusercontent.com/kaldorgreybear/AsheronsCall-VTGoArrow/c24699a26585b9d7d93e4b4d0db02de15deb0dd8/asherons-call_maps_Dungeon_Map_Cache.zip";
        internal const string MapArchiveHash="7CE08C9C71CEA3C2995A538ADA43A7A52D006DCC1B4D047BAFF4670B66E7DB65";
        internal const string MapArchiveName="goarrow-maps-7ce08c9c71cea3c29.zip";
        const int ArchiveLimit=32*1024*1024;
        static readonly object archiveLock=new object();
        static string cacheFolder,verifiedArchive;
        static DateTime retryAfter;

        internal static void Bind(ModuleDefinition module)
        {
            string name=module.Assembly.Name.Name;
            if(name=="uTank2" && module.GetType("uTank2.PluginCore")!=null)
            {
                UseLocalTankDataAtLogin(module);
                foreach(var method in module.GetTypes().SelectMany(t=>t.Methods).Where(m=>m.HasBody))
                    foreach(var instruction in method.Body.Instructions)
                    {
                        if((instruction.Operand as MethodReference)?.FullName=="System.Net.WebRequest System.Net.WebRequest::Create(System.String)")
                            instruction.Operand=module.ImportReference(typeof(PluginDownloads).GetMethod("CreateTankRequest"));
                        if(instruction.OpCode==OpCodes.Ldstr)
                        {
                            if((string)instruction.Operand=="Unable to fetch info about the latest plugin version.")
                                instruction.Operand="Plugin version check unavailable; continuing with the installed version.";
                            if((string)instruction.Operand=="GameInfoDB update failed (")
                                instruction.Operand="GameInfoDB update unavailable; continuing with loaded data (";
                        }
                    }
            }
            if(name=="GoArrow")
            {
                // These maps no longer have a live update service. Keep valid
                // local/user maps instead of expiring them after 1 or 21 days.
                var hud=module.GetType("GoArrow.Huds.DungeonHud");
                if(hud==null)return;
                foreach(var method in hud.Methods.Where(m=>m.HasBody &&
                    (m.Name=="LoadDungeonListFile" || m.Name=="LoadMapFromFile")))
                {
                    var age=method.Parameters.FirstOrDefault(p=>p.Name=="maxAgeDays" && p.ParameterType.MetadataType==MetadataType.Int32);
                    if(age==null)continue;
                    var il=method.Body.GetILProcessor();
                    var first=method.Body.Instructions[0];
                    il.InsertBefore(first,il.Create(OpCodes.Ldc_I4,int.MaxValue));
                    il.InsertBefore(first,il.Create(OpCodes.Starg,age));
                }
            }
        }

        static void UseLocalTankDataAtLogin(ModuleDefinition module)
        {
            var login=module.GetType("uTank2.PluginCore").Methods.FirstOrDefault(m=>
                m.FullName=="System.Void uTank2.PluginCore::as(System.Object,System.EventArgs)" && m.HasBody);
            var database=module.GetType("e0");
            var callback=database?.Methods.FirstOrDefault(m=>
                m.FullName=="System.Void e0::a(System.Boolean,System.IO.TextReader)" && m.HasBody);
            if(login==null || callback==null)return;

            // Match the original version worker dispatch and only the database call in login.
            // The same database updater is also used by the player's /vt getdb command.
            var version=login.Body.Instructions.FirstOrDefault(i=>i.OpCode==OpCodes.Ldstr &&
                (string)i.Operand=="http://auth.virindi.net/plugins/latest.php");
            var start=version?.Previous?.Previous;
            var dispatch=version?.Next?.Next?.Next?.Next;
            var update=login.Body.Instructions.FirstOrDefault(i=>i.OpCode==OpCodes.Callvirt &&
                (i.Operand as MethodReference)?.FullName=="System.Void e0::c()");
            if(start?.OpCode!=OpCodes.Ldarg_0 || version.Previous.OpCode!=OpCodes.Ldfld ||
                version.Next?.OpCode!=OpCodes.Ldarg_0 || version.Next.Next?.OpCode!=OpCodes.Ldftn ||
                version.Next.Next.Next?.OpCode!=OpCodes.Newobj || dispatch?.OpCode!=OpCodes.Callvirt ||
                (dispatch.Operand as MethodReference)?.FullName!="System.Void ia::a(System.String,ia/b)" ||
                dispatch.Next==null || update==null)return;

            // Both remote outcomes converge here. Share the original ready flag, inventory
            // rebuild and subscriber notification with local startup, including their order.
            var body=callback.Body.Instructions;
            var ready=body.FirstOrDefault(i=>i.OpCode==OpCodes.Stfld &&
                (i.Operand as FieldReference)?.FullName=="System.Boolean e0::b" &&
                i.Previous?.OpCode==OpCodes.Ldc_I4_1 && i.Previous.Previous?.OpCode==OpCodes.Ldarg_0);
            var finish=ready?.Previous.Previous;
            if(finish==null || !body.Any(i=>i.OpCode==OpCodes.Leave_S && i.Operand==finish))return;

            var local=new MethodDefinition("ACUnrealFinishGameInfoLoad",
                MethodAttributes.Assembly|MethodAttributes.HideBySig,module.TypeSystem.Void);
            database.Methods.Add(local);
            var localIL=local.Body.GetILProcessor();
            localIL.Emit(OpCodes.Ldarg_0);
            // Keep the common entry instruction in the callback for its existing leave targets.
            int tailIndex=body.IndexOf(finish)+1;
            while(body.Count>tailIndex)
            {
                var instruction=body[tailIndex];
                body.RemoveAt(tailIndex);
                localIL.Append(instruction);
            }
            var callbackIL=callback.Body.GetILProcessor();
            callbackIL.Emit(OpCodes.Call,local);
            callbackIL.Emit(OpCodes.Ret);
            update.Operand=local;
            start.OpCode=OpCodes.Br;
            start.Operand=dispatch.Next;
        }

        public static WebRequest CreateTankRequest(string url)
        {
            var request=WebRequest.Create(url);
            var uri=request.RequestUri;
            if(request is HttpWebRequest && (uri.Scheme=="http" || uri.Scheme=="https") &&
                uri.Host.Equals("auth.virindi.net",StringComparison.OrdinalIgnoreCase) &&
                (uri.AbsolutePath=="/plugins/latest.php" || uri.AbsolutePath=="/plugins/gamedb/get2.php"))
            {
                // Bound manual updates and version checks from other plugin builds.
                request.Timeout=5000;
                ((HttpWebRequest)request).ReadWriteTimeout=5000;
            }
            return request;
        }

        internal static void Prepare(string name,string profile)
        {
            if(name!="GoArrow")return;
            cacheFolder=Path.Combine(profile,".cache");
            var creator=new MapRequestCreator();
            WebRequest.RegisterPrefix("http://ac.lastalias.com/maps/",creator);
            WebRequest.RegisterPrefix("https://ac.lastalias.com/maps/",creator);
        }

        static bool ValidArchive(string path)
        {
            var info=new FileInfo(path);
            if(!info.Exists || info.Length<=0 || info.Length>ArchiveLimit)return false;
            using(var file=info.OpenRead())
            using(var sha=SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(file)).Replace("-","")==MapArchiveHash;
        }

        static string Archive()
        {
            lock(archiveLock)
            {
                if(verifiedArchive!=null && File.Exists(verifiedArchive))return verifiedArchive;
                string path=Path.Combine(cacheFolder,MapArchiveName);
                if(ValidArchive(path))return verifiedArchive=path;
                if(DateTime.UtcNow<retryAfter)throw new WebException("Preserved GoArrow maps are unavailable. Please retry in a minute.");
                retryAfter=DateTime.UtcNow.AddMinutes(1);
                Directory.CreateDirectory(cacheFolder);
                string temporary=path+"."+Guid.NewGuid().ToString("N")+".tmp";
                try
                {
                    var request=(HttpWebRequest)WebRequest.Create(MapArchiveUrl);
                    request.Timeout=15000;request.ReadWriteTimeout=10000;
                    request.UserAgent="ACUnreal-GoArrow-Maps";
                    // Bound the entire transfer, including a slowly trickling body.
                    using(var deadline=new Timer(_=>request.Abort(),null,45000,Timeout.Infinite))
                    using(var response=request.GetResponse())
                    using(var input=response.GetResponseStream())
                    using(var output=File.Create(temporary))
                    {
                        if(response.ContentLength>ArchiveLimit)throw new InvalidDataException("GoArrow map archive is too large.");
                        CopyBounded(input,output,ArchiveLimit);
                    }
                    if(!ValidArchive(temporary))throw new InvalidDataException("GoArrow map archive checksum does not match the preserved maps.");
                    if(File.Exists(path))File.Replace(temporary,path,null);
                    else File.Move(temporary,path);
                    verifiedArchive=path;
                    DecalHost.Display("[GoArrow] Restored preserved dungeon maps for the retired ACMaps service.");
                    return path;
                }
                finally {if(File.Exists(temporary))File.Delete(temporary);}
            }
        }

        static void CopyBounded(Stream input,Stream output,int limit)
        {
            byte[] buffer=new byte[32768];int count,total=0;
            while((count=input.Read(buffer,0,buffer.Length))>0)
            {
                total+=count;
                if(total>limit)throw new InvalidDataException("GoArrow map data exceeds its size limit.");
                output.Write(buffer,0,count);
            }
        }

        static byte[] ReadMap(Uri uri)
        {
            string leaf=uri.AbsolutePath.Substring("/maps/".Length);
            bool index=leaf=="dungeon_ids.csv";
            if(!index && (leaf.Length!=8 || !leaf.EndsWith(".gif",StringComparison.OrdinalIgnoreCase) ||
                !leaf.Substring(0,4).All(Uri.IsHexDigit)))
                throw new WebException("Unknown retired GoArrow map resource.");
            string entryName="Dungeon Map Cache/"+(index?"dungeons.txt":leaf.Substring(0,4).ToUpperInvariant()+".gif");
            using(var file=File.OpenRead(Archive()))
            using(var zip=new ZipArchive(file,ZipArchiveMode.Read))
            {
                var entry=zip.GetEntry(entryName);
                if(entry==null)throw new WebException("This dungeon is not in the preserved GoArrow maps: "+leaf);
                using(var input=entry.Open())
                using(var output=new MemoryStream())
                {
                    CopyBounded(input,output,4*1024*1024);
                    return output.ToArray();
                }
            }
        }

        sealed class MapRequestCreator : IWebRequestCreate
        {
            public WebRequest Create(Uri uri) {return new MapRequest(uri);}
        }
        sealed class MapRequest : WebRequest
        {
            readonly Uri uri;
            volatile bool aborted;
            public MapRequest(Uri uri){this.uri=uri;}
            public override Uri RequestUri=>uri;
            public override string Method {get;set;}="GET";
            public override WebHeaderCollection Headers {get;set;}=new WebHeaderCollection();
            public override RequestCachePolicy CachePolicy {get;set;}
            public override IWebProxy Proxy {get;set;}
            public override ICredentials Credentials {get;set;}
            public override int Timeout {get;set;}=60000;
            public override void Abort(){aborted=true;}
            public override WebResponse GetResponse()
            {
                if(aborted)throw new WebException("Map request canceled.",WebExceptionStatus.RequestCanceled);
                if(Method!="GET")throw new NotSupportedException("Dungeon maps are read-only.");
                var bytes=ReadMap(uri);
                if(aborted)throw new WebException("Map request canceled.",WebExceptionStatus.RequestCanceled);
                return new MapResponse(uri,bytes);
            }
            public override IAsyncResult BeginGetResponse(AsyncCallback callback,object state)
            {
                var completion=new TaskCompletionSource<WebResponse>(state);
                ThreadPool.QueueUserWorkItem(_=>{
                    try{completion.SetResult(GetResponse());}
                    catch(Exception e){completion.SetException(e);}
                    callback?.Invoke(completion.Task);
                });
                return completion.Task;
            }
            public override WebResponse EndGetResponse(IAsyncResult result)
            {return ((Task<WebResponse>)result).GetAwaiter().GetResult();}
        }
        sealed class MapResponse : WebResponse
        {
            readonly MemoryStream stream;
            readonly Uri uri;
            public MapResponse(Uri uri,byte[] bytes){this.uri=uri;stream=new MemoryStream(bytes,false);}
            public override long ContentLength=>stream.Length;
            public override string ContentType=>uri.AbsolutePath.EndsWith(".csv")?"text/plain":"image/gif";
            public override Uri ResponseUri=>uri;
            public override WebHeaderCollection Headers=>new WebHeaderCollection();
            public override Stream GetResponseStream(){return stream;}
            public override void Close(){stream.Dispose();base.Close();}
        }
    }
}

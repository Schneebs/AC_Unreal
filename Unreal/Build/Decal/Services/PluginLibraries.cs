using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using Mono.Cecil;

// Resolve installed libraries in the selected plugin's private host. Loading
// metadata must never start a second copy of the player's macro.
internal sealed class PluginLibraries
{
    readonly string owner;
    PluginLibraries(string owner){this.owner=owner;}
    readonly Dictionary<string,byte[]> images=new Dictionary<string,byte[]>(StringComparer.Ordinal);
    readonly List<string> files=new List<string>();
    internal string Description {get{return string.Join("\n",files);}}

    internal static PluginLibraries Read(string plugin,string owner)
    {
        if(owner!="VirindiItemTool" && owner!="Integrator2Client")return null;
        var result=new PluginLibraries(owner);
        result.ReadLibrary(plugin,"uTank2","VirindiTank","utank2-i.dll");
        if(owner=="VirindiItemTool")result.ReadLibrary(plugin,"VTClassic","VirindiTankClassicLooter","VTClassic.dll");
        return result;
    }

    void ReadLibrary(string plugin,string identity,string directory,string filename)
    {
        string parent=Path.GetDirectoryName(Path.GetFullPath(plugin));
        var paths=new List<string>{Path.Combine(parent,filename),Path.Combine(parent,"..",directory,filename)};
        foreach(var row in Legacy.Registry.Rows.Values)
            if(row.TryGetValue("Assembly",out var assembly) && assembly is string file &&
                string.Equals(Path.GetFileName(file),filename,StringComparison.OrdinalIgnoreCase))
            {
                if(DecalHost.IsLocalDll(file))paths.Add(file);
                if(row.TryGetValue("Path",out var root) && root is string folder)paths.Add(Path.Combine(folder,filename));
            }
        var path=paths.Select(Path.GetFullPath).FirstOrDefault(p=>DecalHost.IsLocalDll(p)&&File.Exists(p));
        if(path==null)throw new FileNotFoundException(owner+" needs the installed "+directory+" library "+filename+".");
        byte[] bytes;
        using(var stream=File.OpenRead(path))
        using(var reader=new BinaryReader(stream))
        {
            if(stream.Length<1||stream.Length>16*1024*1024)throw new InvalidDataException("Invalid library size: "+path);
            bytes=reader.ReadBytes((int)stream.Length);
        }
        using(var meta=ModuleDefinition.ReadModule(new MemoryStream(bytes,false)))
            if(meta.Assembly.Name.Name!=identity)throw new InvalidDataException("Expected "+identity+" in "+path);
        images.Add(identity,DecalHost.BindModule(bytes,identity=="VTClassic"));
        using(var sha=SHA256.Create())files.Add(path+"  SHA-256 "+BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-",""));
    }

    internal void Install()
    {
        var loaded=new Dictionary<string,Assembly>();
        AppDomain.CurrentDomain.AssemblyResolve+=(sender,args)=>{
            string caller=args.RequestingAssembly?.GetName().Name;
            if(caller!=owner && !(owner=="VirindiItemTool" && caller=="VTClassic"))return null;
            var request=new AssemblyName(args.Name);
            if((request.GetPublicKeyToken()?.Length??0)!=0||!images.TryGetValue(request.Name,out var bytes))return null;
            lock(loaded)
            {
                if(!loaded.TryGetValue(request.Name,out var library))
                    loaded[request.Name]=library=Assembly.Load(bytes);
                return library;
            }
        };
    }
}

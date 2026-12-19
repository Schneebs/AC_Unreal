using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using Mono.Cecil;

// One dependency graph per selected extension. Only declared references can
// resolve, and the bytes loaded later are the same bytes fingerprinted at Start.
internal sealed class PluginLibraries
{
    readonly string owner;
    readonly Dictionary<string,byte[]> images=new Dictionary<string,byte[]>(StringComparer.OrdinalIgnoreCase);
    readonly Dictionary<string,HashSet<string>> imports=new Dictionary<string,HashSet<string>>(StringComparer.OrdinalIgnoreCase);
    readonly List<string> files=new List<string>();
    internal readonly HashSet<string> Peers=new HashSet<string>();
    int totalBytes;
    internal PluginLibraries(string owner){this.owner=owner;}
    internal string Description=>files.Count==0?null:string.Join("\n",files);

    internal static string[] PrivateReferences(ModuleDefinition module,ModuleDefinition host,bool lootLibrary)
    {
        if(lootLibrary)return new[]{SharedPlugins.Tank};
        var sdk=new[]{SharedPlugins.Tank,"VTClassic"};
        var references=module.AssemblyReferences.Where(r=>sdk.Contains(r.Name)).ToArray();
        if(references.Length==0)return Array.Empty<string>();
        var bridge=new ApiContract(host);
        // The looter's interfaces exchange vTank types. Mixing its installed
        // base classes with the bridge's LootAction etc. breaks CLR identity.
        if(module.GetTypeReferences().Any(t=>references.Contains(t.Scope) && !bridge.HasType(t)))
            return sdk.Where(id=>references.Any(r=>r.Name==id)).ToArray();
        return Array.Empty<string>();
    }

    static IEnumerable<string> Candidates(string parent,string identity)
    {
        string filename=identity==SharedPlugins.Tank?"utank2-i.dll":identity+".dll";
        yield return Path.Combine(parent,filename);
        if(identity==SharedPlugins.Tank)yield return Path.Combine(parent,identity+".dll");
        if(identity==SharedPlugins.Tank || identity=="VTClassic")
            yield return Path.Combine(parent,"..",identity==SharedPlugins.Tank?"VirindiTank":"VirindiTankClassicLooter",filename);

        // A registered filename need not match the assembly's simple name.
        foreach(var row in Legacy.Registry.Rows.Values)
        {
            if(!row.TryGetValue("Assembly",out var assembly)||!(assembly is string file))continue;
            if(DecalHost.IsLocalDll(file))yield return file;
            else if(row.TryGetValue("Path",out var root) && root is string folder &&
                !string.IsNullOrEmpty(folder) && file==Path.GetFileName(file))
                yield return Path.Combine(folder,file);
        }
    }

    static string Find(string caller,string identity)
    {
        var paths=Candidates(Path.GetDirectoryName(caller),identity).Where(DecalHost.IsLocalDll)
            .Select(Path.GetFullPath).Distinct(StringComparer.OrdinalIgnoreCase);
        foreach(string path in paths)
        {
            if(!File.Exists(path))continue;
            try
            {
                if(String.Equals(AssemblyName.GetAssemblyName(path).Name,identity,StringComparison.OrdinalIgnoreCase))return path;
            }
            catch(BadImageFormatException){} // Native COM registration.
            catch(FileLoadException){}
            catch(IOException){}
        }
        return null;
    }

    internal bool Resolve(string path,string caller,AssemblyNameReference dependency)
    {
        string id=dependency.Name;
        if(string.IsNullOrWhiteSpace(id)||id.IndexOfAny(Path.GetInvalidFileNameChars())>=0||
           dependency.HasPublicKey||(dependency.PublicKeyToken?.Length??0)!=0||
           id.StartsWith("System.",StringComparison.OrdinalIgnoreCase)||id.StartsWith("Decal.",StringComparison.OrdinalIgnoreCase)||
           id.Equals("ACDecalHost",StringComparison.OrdinalIgnoreCase))return false;

        if(!imports.TryGetValue(caller,out var refs))imports.Add(caller,refs=new HashSet<string>(StringComparer.OrdinalIgnoreCase));
        refs.Add(id);
        if(id.Equals(owner,StringComparison.OrdinalIgnoreCase)||images.ContainsKey(id))return true;
        var file=Find(path,id);
        if(file==null)return false;
        if(images.Count>=32)throw new InvalidDataException("Too many managed plugin dependencies.");
        byte[] bytes;
        using(var reader=new BinaryReader(File.OpenRead(file)))
        {
            var length=reader.BaseStream.Length;
            if(length<1||length>16*1024*1024||totalBytes+length>64*1024*1024)
                throw new InvalidDataException("Managed plugin library size limit exceeded: "+file);
            bytes=reader.ReadBytes((int)length);
            if(bytes.Length!=length)throw new EndOfStreamException("Incomplete plugin library: "+file);
            totalBytes+=bytes.Length;
        }
        using(var meta=ModuleDefinition.ReadModule(new MemoryStream(bytes,false)))
            if(!String.Equals(meta.Assembly?.Name.Name,id,StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Expected "+id+" in "+file);
        // Reserve the node before descending so cyclic references terminate.
        images.Add(id,null);
        using(var sha=SHA256.Create())files.Add(file+"  SHA-256 "+BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-",""));
        images[id]=DecalHost.BindModule(bytes,id=="VTClassic",this,file,true);
        return true;
    }

    internal void Install(Assembly root)
    {
        if(images.Count==0)return;
        var loaded=new Dictionary<string,Assembly>(StringComparer.OrdinalIgnoreCase){{owner,root}};
        AppDomain.CurrentDomain.AssemblyResolve+=(sender,args)=>{
            var source=args.RequestingAssembly;
            if(source==null)return null;
            string caller=source.GetName().Name;
            var request=new AssemblyName(args.Name);
            if((request.GetPublicKeyToken()?.Length??0)!=0 || !imports.TryGetValue(caller,out var refs) || !refs.Contains(request.Name))return null;
            lock(loaded)
            {
                if(!loaded.TryGetValue(caller,out var original)||original!=source)return null;
                if(!loaded.TryGetValue(request.Name,out var library))
                {
                    if(!images.TryGetValue(request.Name,out var bytes))return null;
                    loaded[request.Name]=library=Assembly.Load(bytes);
                }
                return library;
            }
        };
    }
}

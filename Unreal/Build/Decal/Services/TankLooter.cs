using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using Microsoft.Win32;

namespace Legacy
{
    // vTank loads its loot provider by CodeBase from a separate Decal registry branch.
    public static class TankLooter
    {
        internal const string Root=@"Software\Decal\LootPlugins";
        internal const string Id="{8bc0d987-6eda-416a-b031-eb7f5acba221}";
        internal static readonly Dictionary<string,object> Registration=new Dictionary<string,object>(StringComparer.OrdinalIgnoreCase);
        static byte[] image;
        static Assembly owner,provider;
        static string filename;
        internal static string Fingerprint {get;private set;}

        internal static void Prepare(string tank)
        {
            Registration.Clear();image=null;provider=null;Fingerprint=null;
            var files=new List<string>();
            foreach(var hive in new[]{RegistryHive.CurrentUser,RegistryHive.LocalMachine})
            using(var root=Microsoft.Win32.RegistryKey.OpenBaseKey(hive,RegistryView.Registry32))
            using(var key=root.OpenSubKey(Root+"\\"+Id))
            {
                if(key?.GetValue("Path") is string folder && key.GetValue("Assembly") is string file &&
                    String.Equals(file,"VTClassic.dll",StringComparison.OrdinalIgnoreCase) &&
                    String.Equals(key.GetValue("Object") as string,"VTClassic.LootCore",StringComparison.Ordinal))
                    files.Add(Path.Combine(folder,file));
            }
            files.Add(Path.Combine(Path.GetDirectoryName(tank),"..","VirindiTankClassicLooter","VTClassic.dll"));
            filename=files.Select(Path.GetFullPath).FirstOrDefault(f=>DecalHost.IsLocalDll(f)&&File.Exists(f));
            if(filename==null)return;
            using(var stream=File.OpenRead(filename))
            using(var reader=new BinaryReader(stream))
            {
                if(stream.Length==0||stream.Length>16*1024*1024)throw new InvalidDataException("Invalid VTClassic.dll size.");
                var bytes=reader.ReadBytes((int)stream.Length);
                using(var module=Mono.Cecil.ModuleDefinition.ReadModule(new MemoryStream(bytes,false)))
                    if(module.Assembly.Name.Name!="VTClassic"||module.GetType("VTClassic.LootCore")==null)
                        throw new InvalidDataException("The installed VTClassic.dll has no Classic Looter entry point.");
                image=DecalHost.BindModule(bytes,true);
                using(var sha=SHA256.Create())Fingerprint=filename+"\n"+BitConverter.ToString(sha.ComputeHash(bytes));
            }
            Registration[""]="Virindi Tank Classic Looter";Registration["Assembly"]="VTClassic.dll";
            Registration["Path"]=Path.GetDirectoryName(filename)+Path.DirectorySeparatorChar;Registration["Object"]="VTClassic.LootCore";
        }
        internal static void Install(Assembly tank)
        {
            owner=tank;
            AppDomain.CurrentDomain.AssemblyResolve+=(s,args)=>{
                if(provider==null||args.RequestingAssembly!=provider)return null;
                var name=new AssemblyName(args.Name);
                return name.Name==owner.GetName().Name && (name.GetPublicKeyToken()?.Length??0)==0?owner:null;
            };
        }
        public static Assembly Load(AssemblyName request)
        {
            if(image==null||!Uri.TryCreate(request.CodeBase,UriKind.Absolute,out var uri)||!uri.IsFile||
                !String.Equals(Path.GetFullPath(uri.LocalPath),filename,StringComparison.OrdinalIgnoreCase))
                throw new FileNotFoundException("No matching installed Classic Looter.");
            return provider??(provider=Assembly.Load(image));
        }
        internal static object CreateProfile()
        {
            if(filename==null)throw new FileNotFoundException("Install the original Virindi Tank Classic Looter to use MagTools loot profiles.");
            var library=provider??Load(new AssemblyName {CodeBase=new Uri(filename).AbsoluteUri});
            return Activator.CreateInstance(library.GetType("VTClassic.LootCore",true));
        }
        internal static bool ValidateProfile(object looter,string filename)
        {
            // LoadProfile catches parse failures internally. Use the original
            // reader's result so a truncated upload cannot look successful.
            var type=looter.GetType().Assembly.GetType("VTClassic.cLootRules",true);
            var rules=Activator.CreateInstance(type,true);
            using(var reader=new StreamReader(filename))
                return (bool)type.GetMethod("Read").Invoke(rules,new object[]{reader,-1});
        }
    }
}

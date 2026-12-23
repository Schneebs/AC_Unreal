using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Windows.Forms;
using Decal.Adapter;

internal static class DecalHost
{
    internal static readonly TextWriter Output = TextWriter.Synchronized(
        new StreamWriter(Console.OpenStandardOutput(), Encoding.ASCII) { AutoFlush = true });
    private static string lastText;
    private static long lastTime;
    private static bool lastView;
    private static string chatText;
    private static bool routeChatOutput;
    private static int chatColor;
    private static long chatTime;
    private static readonly System.Collections.Generic.HashSet<int> chatTargets=new System.Collections.Generic.HashSet<int>();

    internal static void DisplayChat(string text,int color,int target)
    {
        if(routeChatOutput)
        {
            if(String.IsNullOrEmpty(text) || target<0 || target>5)return;
            var line=text.Length<=8192?text:text.Substring(0,8192);
            Output.WriteLine("CHATOUT\t"+color+"\t"+target+"\t"+Convert.ToBase64String(Encoding.UTF8.GetBytes(line)));
            return;
        }
        lock(Output)
        {
            long now=Stopwatch.GetTimestamp();
            // Retail has several chat windows. Collapse one broadcast into our
            // single stream, but preserve repetitions sent to the same window.
            if(chatText==text && chatColor==color && now-chatTime<Stopwatch.Frequency/10 && chatTargets.Add(target))return;
            chatText=text;chatColor=color;chatTime=now;
            chatTargets.Clear();chatTargets.Add(target);
            Display(text);
        }
    }

    internal static void Display(string text) { Display(text,false); }
    internal static void Display(string text,bool fromView)
    {
        if (String.IsNullOrEmpty(text)) return;
        // vTank sends a copy to both its HUD chat and the Decal chat hook.
        // AC:Unreal uses one destination. Keep repetitions on the same channel.
        lock(Output)
        {
            long now=Stopwatch.GetTimestamp();
            if(lastText==text && fromView!=lastView && now-lastTime<Stopwatch.Frequency/10)
            { lastText=null;return; }
            lastText=text;lastTime=now;lastView=fromView;
        }
        if (text.Length > 2048) text = text.Substring(0, 2048);
        Output.WriteLine("TEXT\t" + Convert.ToBase64String(Encoding.UTF8.GetBytes(text)));
    }

    internal static string Decode(string field)
    {
        return Encoding.UTF8.GetString(Convert.FromBase64String(field));
    }

    // Check dependency names from metadata before loading any executable code.
    // This is a compatibility check, never a security boundary.
    internal static byte[] BindAdapter(byte[] image)
    {
        return BindModule(image,false);
    }

    // Window Tool discovers the SDK by assembly name, then reflects on these
    // two types when capturing and restoring a profile.
    static void InstallWindowToolAdapter()
    {
        using(var facade=Mono.Cecil.AssemblyDefinition.CreateAssembly(
            new Mono.Cecil.AssemblyNameDefinition("Decal.Adapter",new Version(2,9,8,3)),
            "Decal.Adapter",Mono.Cecil.ModuleKind.Dll))
        using(var stream=new MemoryStream())
        {
            foreach(var type in new[]{typeof(Decal.Adapter.Wrappers.HooksWrapper),typeof(Decal.Adapter.Wrappers.UIElementType)})
            {
                var target=facade.MainModule.ImportReference(type);
                facade.MainModule.ExportedTypes.Add(new Mono.Cecil.ExportedType(type.Namespace,type.Name,facade.MainModule,target.Scope)
                    {IsForwarder=true,IsPublic=true});
            }
            facade.Write(stream);
            Assembly.Load(stream.ToArray());
        }
    }
    internal static byte[] BindModule(byte[] image,bool lootLibrary,PluginLibraries graph=null,string file=null,bool library=false)
    {
        using (var resolver=new Mono.Cecil.DefaultAssemblyResolver())
        using (var input = new MemoryStream(image, false))
        using (var module = Mono.Cecil.ModuleDefinition.ReadModule(input,new Mono.Cecil.ReaderParameters {AssemblyResolver=resolver}))
        using (var host = Mono.Cecil.ModuleDefinition.ReadModule(typeof(PluginBase).Assembly.Location))
        using (var output = new MemoryStream())
        {
            // Cecil resolves enum defaults again when writing redirected signatures.
            // Test and production hosts can both start in a different directory.
            foreach(var dir in resolver.GetSearchDirectories())resolver.RemoveSearchDirectory(dir);
            resolver.AddSearchDirectory(Path.GetDirectoryName(typeof(PluginBase).Assembly.Location));
            if (module.Assembly == null || module.Assembly.Name.HasPublicKey ||
                (module.Attributes & Mono.Cecil.ModuleAttributes.ILOnly) == 0 ||
                module.Architecture != Mono.Cecil.TargetArchitecture.I386)
                throw new NotSupportedException("Only unsigned managed x86 or AnyCPU plugins are supported.");
            var adapter = module.AssemblyReferences.SingleOrDefault(r => r.Name == "Decal.Adapter");
            if (adapter == null && !library) throw new NotSupportedException("Choose a managed Decal.Adapter plugin.");
            if(adapter==null)adapter=(Mono.Cecil.AssemblyNameReference)module.ImportReference(typeof(PluginBase)).Scope;
            string[] supported = { "Decal.Adapter", "mscorlib", "System", "System.Core", "System.Xml",
                "System.Xml.Linq", "System.Drawing", "System.Windows.Forms", "Microsoft.VisualBasic", "System.Data", "System.Data.SQLite" };
            if(module.AssemblyReferences.Any(r=>r.Name=="System.Web" && BitConverter.ToString(r.PublicKeyToken??new byte[0])=="B0-3F-5F-7F-11-D5-0A-3A"))
                supported=supported.Concat(new[]{"System.Web"}).ToArray();
            if(module.AssemblyReferences.Any(r=>r.Name=="System.Numerics" && BitConverter.ToString(r.PublicKeyToken??new byte[0])=="B7-7A-5C-56-19-34-E0-89"))
                supported=supported.Concat(new[]{"System.Numerics"}).ToArray();
            string name = module.Assembly.Name.Name;
            bool extended = (name=="uTank2" || name=="GoArrow") && module.GetType(name+".PluginCore")!=null;
            string[] services = { "Decal.FileService","Decal.Interop.Filters","Decal.Interop.Core","Decal.Interop.Input","Decal.Interop.Render",
                "Decal.Interop.Net","Decal.Interop.SpellFilter",
                "VirindiViewService","VirindiHotkeySystem","VirindiHUDs","VCS5","ICSharpCode.SharpZipLib","Interop.RenderHookLib" };
            var runtimes=module.AssemblyReferences.Where(r=>r.Name=="Microsoft.DirectX.DirectInput" || r.Name=="Microsoft.DirectX").ToArray();
            foreach(var runtime in runtimes)
            {
                if(BitConverter.ToString(runtime.PublicKeyToken ?? new byte[0])!="31-BF-38-56-AD-36-4E-35")
                    throw new NotSupportedException("Unrecognized Managed DirectX runtime identity: "+runtime.Name);
                try
                {
                    if(!Assembly.ReflectionOnlyLoad(runtime.FullName).GlobalAssemblyCache)
                        throw new FileNotFoundException();
                }
                catch(FileNotFoundException)
                {
                    throw new NotSupportedException("The plugin requires the installed Microsoft Managed DirectX runtime: "+runtime.FullName);
                }
            }
            bool integrator=name=="Integrator2Client" && module.GetType("Integrator2Client.PluginCore")!=null;
            bool targetHud=name==SharedPlugins.Target && module.GetType("TargetHUD.PluginCore")!=null;
            bool mag=name=="MagTools" && module.GetType("MagTools.PluginCore")!=null;
            bool magFilter=name=="MagFilter" && module.GetType("MagFilter.FilterCore")?.BaseType?.FullName=="Decal.Adapter.FilterBase";
            bool thwarg=name=="ThwargFilter" && module.GetType("ThwargFilter.FilterCore")?.BaseType?.FullName=="Decal.Adapter.FilterBase";
            // ThwargFilter 7.5 ships Json.NET 13. Older builds still use 7.
            // RunWithSkins also requires an exact identity match in the filter folder.
            if(thwarg && module.AssemblyReferences.Any(r=>
                r.FullName=="Newtonsoft.Json, Version=7.0.0.0, Culture=neutral, PublicKeyToken=30ad4fe6b2a6aeed" ||
                r.FullName=="Newtonsoft.Json, Version=13.0.0.0, Culture=neutral, PublicKeyToken=30ad4fe6b2a6aeed"))
                supported=supported.Concat(new[]{"Newtonsoft.Json"}).ToArray();
            // Prefer live service contracts for every consumer. Code using the
            // full loot SDK needs matching uTank2 and VTClassic type identities.
            var libraries=PluginLibraries.PrivateReferences(module,host,lootLibrary);
            services=services.Concat(SharedPlugins.Contracts.Except(libraries)).ToArray();
            // Plugins using classic controls share the same managed ILayer
            // contract. Validate their actual Inject members below.
            if(!extended)services=services.Concat(new[]{"Decal.Interop.Inject","Decal.Interop.Controls"}).ToArray();
            if(graph!=null)
            {
                graph.Peers.UnionWith(module.AssemblyReferences.Select(r=>r.Name).Intersect(SharedPlugins.Contracts).Except(libraries));
                foreach(var id in libraries)
                {
                    var dependency=module.AssemblyReferences.FirstOrDefault(r=>r.Name==id);
                    if(dependency!=null && !graph.Resolve(file,name,dependency))
                        throw new NotSupportedException(name+" needs the installed "+id+" library.");
                }
            }
            var known=supported.Concat(services).Concat(libraries).Concat(runtimes.Select(r=>r.Name));
            var missing = module.AssemblyReferences.Where(r=>r!=adapter && !known.Contains(r.Name) &&
                (graph==null||!graph.Resolve(file,name,r))).Select(r=>r.Name).ToArray();
            if (missing.Length > 0)
            {
                throw new NotSupportedException("Unsupported dependencies include " + String.Join(", ", missing.Take(6)) + ".");
            }
            foreach(var method in module.GetMemberReferences().OfType<Mono.Cecil.MethodReference>())
            {
                if(integrator && method.FullName=="System.Net.IPAddress[] System.Net.Dns::GetHostAddresses(System.String)")
                    method.DeclaringType=new Mono.Cecil.TypeReference("Legacy","Integrator",module,adapter);
                if((mag || thwarg) && method.FullName=="System.Diagnostics.FileVersionInfo System.Diagnostics.FileVersionInfo::GetVersionInfo(System.String)")
                {method.DeclaringType=new Mono.Cecil.TypeReference("Legacy","Folders",module,adapter);method.Name="Version";}
                if(method.FullName=="System.String System.Environment::GetFolderPath(System.Environment/SpecialFolder)")
                    method.DeclaringType=new Mono.Cecil.TypeReference("Legacy","Folders",module,adapter);
                if(method.FullName=="System.Int32 System.Runtime.InteropServices.Marshal::ReleaseComObject(System.Object)")
                    method.DeclaringType=new Mono.Cecil.TypeReference("Legacy","Interop",module,adapter);
                if(method.Name==".ctor" && method.DeclaringType.Namespace.StartsWith("Decal.Interop.") &&
                    method.Parameters.Count==2 && method.Parameters[1].ParameterType.MetadataType==Mono.Cecil.MetadataType.UIntPtr)
                    method.Parameters[1].ParameterType=module.TypeSystem.IntPtr;
            }
            if(!extended)
            {
                using(var view=Mono.Cecil.ModuleDefinition.ReadModule(typeof(VirindiViewService.Service).Assembly.Location))
                using(var keys=Mono.Cecil.ModuleDefinition.ReadModule(typeof(VirindiHotkeySystem.VHotkeySystem).Assembly.Location))
                {
                    foreach(var reference in module.AssemblyReferences.Where(r=>r==adapter || services.Contains(r.Name)))
                    {
                        var target=reference.Name=="VirindiViewService"?view:reference.Name=="VirindiHotkeySystem"?keys:host;
                        var contract=new ApiContract(target);
                        var absent=module.GetTypeReferences().Where(t=>t.Scope==reference && !contract.HasType(t)).Select(t=>t.FullName)
                            .Concat(module.GetMemberReferences().Where(m=>m.DeclaringType.Scope==reference && !contract.HasMember(m)).Select(m=>m.FullName)).Take(4).ToArray();
                        if(absent.Length>0)throw new NotSupportedException("Unsupported "+reference.Name+" APIs\n"+String.Join("\n",absent));
                    }
                }
            }

            var registryTypes=module.GetTypeReferences().Where(t=>t.FullName=="Microsoft.Win32.Registry" || t.FullName=="Microsoft.Win32.RegistryKey").ToArray();
            if(!extended && registryTypes.Length>0)
            {
                var available=host.GetTypes().Where(t=>t.Namespace=="Legacy" && (t.Name=="Registry" || t.Name=="RegistryKey"))
                    .SelectMany(t=>t.Methods.Where(m=>m.IsPublic && m.Name!="SetValue").Select(m=>m.FullName)
                        .Concat(t.Fields.Where(f=>f.IsPublic).Select(f=>f.FullName)));
                var requested=module.GetMemberReferences().Where(m=>registryTypes.Contains(m.DeclaringType))
                    .Select(m=>m.FullName.Replace("Microsoft.Win32.RegistryKey","Legacy.RegistryKey").Replace("Microsoft.Win32.Registry::","Legacy.Registry::"));
                var unavailable=requested.Except(available).FirstOrDefault();
                if(unavailable!=null)throw new NotSupportedException("Unsupported registry API: "+unavailable);
            }
            foreach(var type in registryTypes)
            {
                type.Scope=adapter;
                type.Namespace="Legacy";
            }
            foreach(var reference in module.AssemblyReferences.Where(r=>services.Contains(r.Name)))
            {
                var replacement = reference.Name=="VirindiViewService" ? typeof(VirindiViewService.Service).Assembly.GetName() :
                    reference.Name=="VirindiHotkeySystem" ? typeof(VirindiHotkeySystem.VHotkeySystem).Assembly.GetName() : typeof(PluginBase).Assembly.GetName();
                reference.Name=replacement.Name;
                reference.Version=replacement.Version;
                reference.Attributes=0;
                reference.PublicKeyToken=new byte[0];
            }

            // The SDK is strong-named. Bind only this in-memory copy to our
            // own assembly identity. Never spoof the SDK or edit files on disk.
            adapter.Name = host.Assembly.Name.Name;
            adapter.Version = host.Assembly.Name.Version;
            adapter.Attributes = 0;
            adapter.PublicKeyToken = new byte[0];
            if(magFilter || mag || thwarg)Legacy.MagClient.Bind(module,magFilter,thwarg);
            if(targetHud || name=="ChaosHelper")
            {
                // Reload authored layouts and configs from the installation. Save this client's preferences privately.
                foreach(var method in module.GetTypes().SelectMany(t=>t.Methods).Where(m=>m.HasBody))
                foreach(var instruction in method.Body.Instructions)
                    if((instruction.Operand as Mono.Cecil.MethodReference)?.FullName=="System.String System.Reflection.Assembly::get_Location()" &&
                       (instruction.Previous?.Operand as Mono.Cecil.MethodReference)?.FullName=="System.Reflection.Assembly System.Reflection.Assembly::GetExecutingAssembly()")
                    {
                        instruction.OpCode=Mono.Cecil.Cil.OpCodes.Call;
                        bool readsLayout=method.DeclaringType.FullName=="ChaosHelper.Util" &&
                            (method.Name=="GetConfig"||method.Name=="GetListofConfigs"||method.Name=="LoadLayout");
                        instruction.Operand=module.ImportReference(typeof(Legacy.Folders).GetMethod(readsLayout?"InstalledLocation":"PluginLocation"));
                    }
            }
            if(name=="ChaosHelper")
            {
                // The original caller falls through to the host chat parser, which routes plugin and game commands.
                var dispatch=module.GetType("ChaosHelper.PluginCore")?.Methods.FirstOrDefault(m=>m.HasBody &&
                    m.FullName=="System.Boolean ChaosHelper.PluginCore::Decal_DispatchOnChatCommand(System.String)" &&
                    m.Body.Instructions.Any(i=>(i.Operand as Mono.Cecil.MethodReference)?.FullName=="System.Int32 ChaosHelper.PluginCore::DispatchOnChatCommand(System.IntPtr&,System.Int32)"));
                if(dispatch!=null)
                {
                    dispatch.Body=new Mono.Cecil.Cil.MethodBody(dispatch);
                    var il=dispatch.Body.GetILProcessor();
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ldc_I4_0);
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
                }
            }
            if(name=="uTank2")
            {
                // The user has enabled this plugin. Expose its original relay to
                // the client's bounded shared-service dispatcher. No retail file is changed.
                var core=module.GetType("uTank2.PluginCore");
                var relay=core.NestedTypes.Single(t=>t.Name=="cExternalInterfaceTrustedRelay");
                var factory=new Mono.Cecil.MethodDefinition("ACUnrealSharedInterface",
                    Mono.Cecil.MethodAttributes.Public|Mono.Cecil.MethodAttributes.Static,relay);
                core.Methods.Add(factory);
                var factoryIl=factory.Body.GetILProcessor();
                factoryIl.Emit(Mono.Cecil.Cil.OpCodes.Ldc_I4,7);
                factoryIl.Emit(Mono.Cecil.Cil.OpCodes.Newobj,relay.Methods.Single(m=>m.IsConstructor&&m.Parameters.Count==1));
                factoryIl.Emit(Mono.Cecil.Cil.OpCodes.Ret);
                foreach(var method in module.GetTypes().SelectMany(t=>t.Methods).Where(m=>m.HasBody &&
                    m.Body.Instructions.Any(i=>Equals(i.Operand,Legacy.TankLooter.Root))))
                    foreach(var i in method.Body.Instructions.Where(i=>(i.Operand as Mono.Cecil.MethodReference)?.FullName==
                        "System.Reflection.Assembly System.Reflection.Assembly::Load(System.Reflection.AssemblyName)"))
                        i.Operand=module.ImportReference(typeof(Legacy.TankLooter).GetMethod("Load"));
                BindTankGeometry(module);
                var keyLookup=module.GetType("bu")?.Methods.FirstOrDefault(m=>m.FullName=="System.Int32 bu::a(System.String)" && m.HasBody &&
                    m.Body.Instructions.Any(i=>(i.Operand as Mono.Cecil.MethodReference)?.Name=="GetKeyboardMapping"));
                if(keyLookup!=null)
                {
                    // This version caches the mapping forever. Unreal can rebind keys while the macro runs.
                    keyLookup.Body=new Mono.Cecil.Cil.MethodBody(keyLookup);
                    var il=keyLookup.Body.GetILProcessor();
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_0);
                    il.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.TankSteering).GetMethod("MappedKey")));
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
                }
                BindTankSteering(module,"fd","System.Void fd::a()");
                BindTankSteering(module,"w","System.Void w::a(System.Object,System.EventArgs)");
                // The retail route dispatcher first asks native Decal whether it handled the command.
                // Let the original caller fall through to HooksWrapper.InvokeChatParser in this host.
                var dispatch=module.GetType("f9")?.Methods.FirstOrDefault(m=>m.IsStatic&&m.HasBody&&
                    m.FullName=="System.Boolean f9::k(System.String)"&&m.Body.Instructions.Any(i=>
                        (i.Operand as Mono.Cecil.MethodReference)?.FullName=="System.Int32 f9::DispatchOnChatCommand(System.IntPtr&,System.Int32)"));
                if(dispatch!=null)
                {
                    dispatch.Body=new Mono.Cecil.Cil.MethodBody(dispatch);
                    var il=dispatch.Body.GetILProcessor();
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ldc_I4_0);
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
                }
                BindTankCombat(module,"System.Void f9::l(System.Int32)","RequestHealth");
                BindTankCombat(module,"System.Void f9::b(System.Int32,System.Int32)","Cast");
                BindTankCombat(module,"System.Void f9::a(System.Int32,System.Boolean,System.Int32)","WieldMelee");
                BindTankCombat(module,"System.Boolean f9::a(System.Single)","AttackPower");
                BindTankCombat(module,"System.Boolean f9::k(System.Int32)","AttackHeight");
                BindTankCombat(module,"System.Boolean f9::a(System.Int32,System.Single)","Attack");
                BindTankCombat(module,"System.Boolean f9::d()","Cancel");
                BindTankPosition(module,"fu","d fu::b(Decal.Adapter.Wrappers.HooksWrapper)");
                BindTankPosition(module,"f9","uTank2.sCoord f9::a(System.Int32,Decal.Adapter.Wrappers.HooksWrapper)");
                BindTankDoorState(module);
                // This retail helper obtains base/buffed skill through acclient's native
                // character object. Supply the same value from our character snapshot.
                var reader=module.GetType("f9")?.Methods.FirstOrDefault(m=>m.FullName=="System.Int32 f9::b(System.Int32,System.Boolean)");
                if(reader!=null && reader.IsStatic && reader.HasBody && reader.Body.Instructions.Any(i=>
                    (i.Operand as Mono.Cecil.MethodReference)?.FullName=="System.IntPtr Decal.Adapter.Wrappers.HooksWrapper::WeenieObject(System.Int32)") &&
                    reader.Body.Instructions.Any(i=>(i.Operand as Mono.Cecil.MethodReference)?.Name=="GetDelegateForFunctionPointer"))
                {
                    reader.Body=new Mono.Cecil.Cil.MethodBody(reader);
                    var il=reader.Body.GetILProcessor();
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_0);
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_1);
                    il.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.PlayerStats).GetMethod("SkillValue")));
                    il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
                }
            }
            if(module.GetType("AcClient.ClientFellowshipSystem")!=null ||
                module.GetMemberReferences().Any(m=>m.Name=="GetPhysicsObjectPtr"))Legacy.ClientQueries.Bind(module);
            Legacy.PluginDownloads.Bind(module);
            module.Write(output);
            return output.ToArray();
        }
    }

    static void BindTankGeometry(Mono.Cecil.ModuleDefinition module)
    {
        // Both original checks use pointer-backed acclient physics. Preserve
        // the projectile-awareness setting and the no-projectile shortcut.
        var pet=module.GetType("bm")?.Methods.FirstOrDefault(m=>m.FullName=="System.Boolean bm::a()"&&m.IsStatic&&m.HasBody);
        if(pet!=null&&pet.Body.Instructions.Any(i=>i.Operand as string=="Warning: geometry system encountered an error."))
        {
            pet.Body=new Mono.Cecil.Cil.MethodBody(pet);
            var il=pet.Body.GetILProcessor();
            il.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.TankGeometry).GetMethod("Pet")));
            il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
        }
        var shot=module.GetType("cz")?.Methods.FirstOrDefault(m=>m.FullName=="System.Boolean cz::a(l,System.Int32,ha)"&&m.IsStatic&&m.HasBody);
        if(shot==null)return;
        var operands=shot.Body.Instructions.Select(i=>i.Operand).ToArray();
        var enabled=operands.OfType<Mono.Cecil.MethodReference>().FirstOrDefault(m=>m.FullName=="System.Boolean f3::k(System.String)");
        var setting=operands.OfType<Mono.Cecil.MethodReference>().FirstOrDefault(m=>m.FullName=="System.Double f3::i(System.String)");
        if(enabled==null||setting==null||!operands.Contains("UseProjectileAwareness")||!operands.Contains("CollisionProjectileRadius"))return;
        shot.Body=new Mono.Cecil.Cil.MethodBody(shot);
        var code=shot.Body.GetILProcessor();
        var allow=code.Create(Mono.Cecil.Cil.OpCodes.Ldc_I4_1);
        code.Emit(Mono.Cecil.Cil.OpCodes.Ldstr,"UseProjectileAwareness");
        code.Emit(Mono.Cecil.Cil.OpCodes.Call,enabled);
        code.Emit(Mono.Cecil.Cil.OpCodes.Brfalse,allow);
        code.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_0);
        code.Emit(Mono.Cecil.Cil.OpCodes.Brfalse,allow);
        foreach(var parameter in shot.Parameters)code.Emit(Mono.Cecil.Cil.OpCodes.Ldarg,parameter);
        foreach(string name in new[]{"CollisionProjectileRadius","CollisionStepDistance"})
        {
            code.Emit(Mono.Cecil.Cil.OpCodes.Ldstr,name);
            code.Emit(Mono.Cecil.Cil.OpCodes.Call,setting);
        }
        code.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.TankGeometry).GetMethod("Projectile")));
        code.Emit(Mono.Cecil.Cil.OpCodes.Ret);
        code.Append(allow);
        code.Emit(Mono.Cecil.Cil.OpCodes.Ret);
    }

    static void BindTankDoorState(Mono.Cecil.ModuleDefinition module)
    {
        // fu refreshes its cached open flag from CPhysicsObj's Ethereal bit before using a door.
        var method=module.GetType("fu")?.Methods.FirstOrDefault(m=>m.FullName=="System.Void fu::a(Decal.Adapter.Wrappers.HooksWrapper)" && m.HasBody);
        if(method==null)return;
        var ops=method.Body.Instructions;
        if(!ops.Any(i=>(i.Operand as Mono.Cecil.MethodReference)?.FullName==
            "System.IntPtr Decal.Adapter.Wrappers.HooksWrapper::PhysicsObject(System.Int32)"))return;
        var id=ops.Where(i=>i.OpCode==Mono.Cecil.Cil.OpCodes.Ldfld)
            .Select(i=>(Mono.Cecil.FieldReference)i.Operand)
            .FirstOrDefault(f=>f.DeclaringType==method.DeclaringType && f.FieldType.MetadataType==Mono.Cecil.MetadataType.Int32);
        var open=ops.Where(i=>i.OpCode==Mono.Cecil.Cil.OpCodes.Stfld)
            .Select(i=>(Mono.Cecil.FieldReference)i.Operand)
            .FirstOrDefault(f=>f.DeclaringType==method.DeclaringType && f.FieldType.MetadataType==Mono.Cecil.MetadataType.Boolean);
        if(id==null||open==null)return;
        method.Body=new Mono.Cecil.Cil.MethodBody(method);
        var il=method.Body.GetILProcessor();
        il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_0);
        il.Emit(Mono.Cecil.Cil.OpCodes.Ldfld,id);
        il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_0);
        il.Emit(Mono.Cecil.Cil.OpCodes.Ldflda,open);
        il.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.PlayerStats).GetMethod("ReadDoorOpen")));
        il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
    }

    static void BindTankCombat(Mono.Cecil.ModuleDefinition module,string signature,string action)
    {
        var method=module.GetType("f9")?.Methods.FirstOrDefault(m=>m.FullName==signature&&m.IsStatic&&m.HasBody);
        if(method==null||!method.Body.Instructions.Any(i=>i.Operand is Mono.Cecil.MethodReference r&&
            (r.Name=="GetDelegateForFunctionPointer"||r.FullName=="System.Int32 f9::h(System.String)")))return;
        method.Body=new Mono.Cecil.Cil.MethodBody(method);
        var il=method.Body.GetILProcessor();
        foreach(var parameter in method.Parameters)il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg,parameter);
        il.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.TankCombat).GetMethod(action)));
        il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
    }

    // The route and face controllers compare their desired compass bearing
    // with retail's live physics heading before posting a left/right key.
    static void BindTankSteering(Mono.Cecil.ModuleDefinition module,string owner,string signature)
    {
        var method=module.GetType(owner)?.Methods.FirstOrDefault(m=>m.FullName==signature&&m.HasBody);
        var compare=method?.Body.Instructions.FirstOrDefault(i=>
            (i.Operand as Mono.Cecil.MethodReference)?.FullName=="System.Boolean f9::c(System.Double,System.Double)");
        if(compare==null)return;
        var il=method.Body.GetILProcessor();
        il.InsertBefore(compare,il.Create(Mono.Cecil.Cil.OpCodes.Call,
            module.ImportReference(typeof(Legacy.TankSteering).GetMethod("TrackBearing"))));
    }

    // Keep the original coordinate conversion and missing-position result.
    // The helper has no retail physics object. Read its replicated AC cell and XYZ instead.
    static void BindTankPosition(Mono.Cecil.ModuleDefinition module,string owner,string signature)
    {
        var method=module.GetType(owner)?.Methods.FirstOrDefault(m=>m.FullName==signature&&m.HasBody);
        if(method==null)return;
        var members=method.Body.Instructions.Select(i=>i.Operand).OfType<Mono.Cecil.MethodReference>().ToArray();
        var convert=members.FirstOrDefault(m=>m.ReturnType.FullName==method.ReturnType.FullName&&m.Parameters.Count==4);
        var absent=members.FirstOrDefault(m=>m.Parameters.Count==0&&(m.Name=="get_NoWhere"||
            (m.Name==".ctor"&&m.DeclaringType.FullName==method.ReturnType.FullName)));
        var id=method.Body.Instructions.Select(i=>i.Operand).OfType<Mono.Cecil.FieldReference>()
            .FirstOrDefault(f=>f.DeclaringType==method.DeclaringType&&f.FieldType.MetadataType==Mono.Cecil.MetadataType.Int32);
        if(convert==null||absent==null||(!method.IsStatic&&id==null)||!members.Any(m=>m.Name=="PhysicsObject"))return;
        method.Body=new Mono.Cecil.Cil.MethodBody(method){InitLocals=true};
        var il=method.Body.GetILProcessor();
        il.Emit(Mono.Cecil.Cil.OpCodes.Ldarg_0);
        if(!method.IsStatic)il.Emit(Mono.Cecil.Cil.OpCodes.Ldfld,id);
        for(int i=0;i<4;i++)
        {
            var v=new Mono.Cecil.Cil.VariableDefinition(i==3?module.TypeSystem.Int32:module.TypeSystem.Single);
            method.Body.Variables.Add(v);il.Emit(Mono.Cecil.Cil.OpCodes.Ldloca,v);
        }
        il.Emit(Mono.Cecil.Cil.OpCodes.Call,module.ImportReference(typeof(Legacy.PlayerStats).GetMethod("Position")));
        var success=il.Create(Mono.Cecil.Cil.OpCodes.Nop);
        il.Emit(Mono.Cecil.Cil.OpCodes.Brtrue,success);
        il.Emit(absent.Name==".ctor"?Mono.Cecil.Cil.OpCodes.Newobj:Mono.Cecil.Cil.OpCodes.Call,absent);
        il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
        il.Append(success);
        for(int i=0;i<4;i++)
        {
            il.Emit(Mono.Cecil.Cil.OpCodes.Ldloc,method.Body.Variables[i]);
            if(convert.Parameters[i].ParameterType.MetadataType==Mono.Cecil.MetadataType.Double)il.Emit(Mono.Cecil.Cil.OpCodes.Conv_R8);
        }
        il.Emit(Mono.Cecil.Cil.OpCodes.Call,convert);
        il.Emit(Mono.Cecil.Cil.OpCodes.Ret);
    }

    internal static void Run(byte[] boundImage, string path, TextReader input, string registeredType)
    {
        RunWithSkins(boundImage,path,input,registeredType,new SavedVvsSkins(path));
    }

    // Decal has no slash-command registration table. A handler comparing both
    // "/prefix" and "/prefix subcommand" declares a local command family.
    // Do not claim unrelated chat that the plugin only monitors or emits.
    static string[] CommandPrefixes(Mono.Cecil.ModuleDefinition module)
    {
        var names=new System.Collections.Generic.HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach(var handler in module.GetTypes().SelectMany(t=>t.Methods).Where(m=>m.HasBody &&
            m.Parameters.Any(p=>p.ParameterType.FullName=="Decal.Adapter.ChatParserInterceptEventArgs")))
        {
            var literals=handler.Body.Instructions.Where(i=>i.OpCode==Mono.Cecil.Cil.OpCodes.Ldstr &&
                i.Next?.Operand is Mono.Cecil.MethodReference call && call.DeclaringType.FullName=="System.String" &&
                (call.Name=="op_Equality"||call.Name=="Equals"||call.Name=="StartsWith"))
                .Select(i=>(string)i.Operand).Where(s=>s.StartsWith("/",StringComparison.Ordinal)).ToArray();
            foreach(var prefix in literals.Where(s=>s.Length>1 && s.Length<=25 && s.Skip(1).All(Char.IsLetterOrDigit)))
                if(literals.Any(s=>s.StartsWith(prefix+" ",StringComparison.OrdinalIgnoreCase)))names.Add(prefix.Substring(1).ToLowerInvariant());
        }
        return names.Take(8).ToArray();
    }

    internal static void RunWithSkins(byte[] boundImage,string path,TextReader input,string registeredType,SavedVvsSkins settings)
    {
        var contract = typeof(PluginBase).Assembly;
        var views=typeof(VirindiViewService.Service).Assembly;
        var hotkeys=typeof(VirindiHotkeySystem.VHotkeySystem).Assembly;
        AppDomain.CurrentDomain.AssemblyResolve += (sender, args) =>
            args.Name==contract.FullName ? contract : args.Name==views.FullName ? views : args.Name==hotkeys.FullName ? hotkeys : null;
        var assembly = Assembly.Load(boundImage);
        pluginLibraries?.Install(assembly);
        if(assembly.GetName().Name=="VirindiWindowTool" || assembly.GetName().Name=="ThwargFilter")InstallWindowToolAdapter();
        foreach(var dependency in assembly.GetReferencedAssemblies().Where(r=>r.Name=="System.Data.SQLite" ||
            (assembly.GetName().Name=="ThwargFilter" && r.Name=="Newtonsoft.Json")))
        {
            string file=Path.Combine(Path.GetDirectoryName(Path.GetFullPath(path)),dependency.Name+".dll");
            if(!File.Exists(file) || !String.Equals(AssemblyName.GetAssemblyName(file).FullName,dependency.FullName,StringComparison.OrdinalIgnoreCase))
                throw new NotSupportedException("The plugin needs its matching "+dependency.Name+".dll in the plugin folder.");
            AppDomain.CurrentDomain.AssemblyResolve+=(sender,args)=>
                args.RequestingAssembly==assembly && args.Name==dependency.FullName?Assembly.LoadFrom(file):null;
        }
        var name=assembly.GetName().Name;
        if(name=="uTank2")
        {
            if(!preparedTankLooter)Legacy.TankLooter.Prepare(path);
            Legacy.TankLooter.Install(assembly);
        }
        var entry=(name=="uTank2" || name=="GoArrow")?assembly.GetType(name+".PluginCore",true):null;
        bool needsTables,hasServices,readsChat,readsTrade,readsActionComplete,readsCharacterWire,readsIdCompletion,readsChatClicks;
        bool readsRoster,readsRotation;
        string[] peers,commands;
        using(var bytes=new MemoryStream(boundImage,false))
        using(var meta=Mono.Cecil.ModuleDefinition.ReadModule(bytes))
        {
            var refs=meta.GetTypeReferences().ToArray();
            peers=pluginLibraries?.Peers.ToArray()??SharedPlugins.References(meta);
            commands=CommandPrefixes(meta);
            needsTables=name=="uTank2" || refs.Any(t=>t.Namespace=="Decal.Interop.SpellFilter" || t.Namespace=="Decal.Filters" &&
                (t.Name=="SpellTable" || t.Name=="ComponentTable" || t.Name=="MaterialTable" || t.Name=="SpeciesTable" || t.Name=="SkillTable" || t.Name=="Spell"));
            var members=meta.GetMemberReferences().ToArray();
            readsRoster=members.Any(m=>m.DeclaringType.FullName=="Decal.Adapter.Wrappers.CharacterFilter" && m.Name=="get_Characters");
            readsRotation=members.Any(m=>m.DeclaringType.FullName=="Decal.Adapter.Wrappers.WorldObject" && m.Name=="Orientation");
            var events=meta.GetTypes().SelectMany(t=>t.Methods).SelectMany(m=>m.CustomAttributes)
                .Where(a=>a.AttributeType.FullName=="Decal.Adapter.BaseEventAttribute" && a.ConstructorArguments.Count>0)
                .Select(a=>new {Event=a.ConstructorArguments[0].Value as string,
                    Filter=a.ConstructorArguments.Count>1?a.ConstructorArguments[1].Value as string:null}).ToArray();
            bool echoEvents=events.Any(e=>e.Filter=="EchoFilter" || (String.IsNullOrEmpty(e.Filter) &&
                (e.Event=="ServerDispatch" || e.Event=="ClientDispatch")));
            Snapshot.TracksWorld=name=="uTank2" || name=="VirindiItemTool" || echoEvents || events.Any(e=>e.Event=="MessageProcessed") || members.Any(m=>
                (m.Name=="get_EchoFilter" && m.DeclaringType.FullName=="Decal.Adapter.CoreManager") ||
                (m.DeclaringType.Namespace=="Decal.Interop.Filters" && (m.Name=="add_EchoServer" || m.Name=="add_EchoClient")) ||
                m.Name=="add_ServerDispatch" || m.Name=="add_ClientDispatch" || m.Name=="add_MessageProcessed");
            Snapshot.TracksFellows=Snapshot.TracksWorld || refs.Any(t=>t.FullName=="Legacy.ClientQueries") || events.Any(e=>e.Event=="ChangeFellowship") ||
                members.Any(m=>m.Name=="add_ChangeFellowship");
            readsActionComplete=events.Any(e=>e.Event=="ActionComplete") || members.Any(m=>m.Name=="add_ActionComplete" &&
                m.DeclaringType.FullName=="Decal.Adapter.Wrappers.CharacterFilter");
            string[] tradeEvents={"EnterTrade","AcceptTrade","EndTrade","AddTradeItem","DeclineTrade","ResetTrade","FailToAddTradeItem","FailToCompleteTrade"};
            readsTrade=events.Any(e=>tradeEvents.Contains(e.Event)) || members.Any(m=>
                m.DeclaringType.FullName=="Decal.Adapter.Wrappers.WorldFilter" && tradeEvents.Any(n=>m.Name=="add_"+n));
            readsChat=events.Any(e=>e.Event=="ChatBoxMessage" || e.Event=="StatusBoxMessage") || members.Any(m=>
                m.Name=="add_ChatBoxMessage" || m.Name=="add_StatusTextIntercept" || m.Name=="add_StatusBoxMessage");
            readsChatClicks=events.Any(e=>e.Event=="ChatNameClicked") || members.Any(m=>m.Name=="add_ChatNameClicked");
            string[] characterWireEvents={"ChangeOption","ChangeSpellbar","SpellbookChange","StatusMessage"};
            readsCharacterWire=events.Any(e=>characterWireEvents.Contains(e.Event)) || members.Any(m=>
                m.DeclaringType.FullName=="Decal.Adapter.Wrappers.CharacterFilter" &&
                (m.Name=="SpellBar" || m.Name=="GetCharProperty" || characterWireEvents.Any(n=>m.Name=="add_"+n)));
            readsIdCompletion=events.Any(e=>e.Event=="UserIDRequestProcessed") || members.Any(m=>
                m.DeclaringType.FullName=="Decal.Adapter.IDQueue.FairIDQueue" &&
                (m.Name=="ShortcircuitID" || m.Name=="add_UserIDRequestProcessed"));
            string[] coreWorldEvents={"ItemSelected","ItemDestroyed","ContainerOpened","RegionChange3D"};
            bool readsCoreWorld=events.Any(e=>e.Filter=="WorldFilter" || coreWorldEvents.Contains(e.Event)) || members.Any(m=>coreWorldEvents.Any(n=>m.Name=="add_"+n));
            bool readsCharacter=events.Any(e=>e.Filter=="CharacterFilter" && e.Event!="Login" && e.Event!="LoginComplete" && e.Event!="Logoff") ||
                members.Any(m=>m.DeclaringType.FullName=="Decal.Adapter.Wrappers.CharacterFilter" &&
                m.Name!="get_Id" && m.Name!="get_Name" && m.Name!="get_Server" &&
                !m.Name.StartsWith("add_Login",StringComparison.Ordinal) && !m.Name.StartsWith("remove_Login",StringComparison.Ordinal) &&
                m.Name!="add_Logoff" && m.Name!="remove_Logoff");
            bool usesGameActions=members.Any(m=>m.DeclaringType.FullName=="Decal.Adapter.Wrappers.HooksWrapper" &&
                m.Name!="AddChatText" && m.Name!="AddChatTextRaw");
            hasServices=Snapshot.TracksFellows || readsCoreWorld || readsTrade || readsIdCompletion || readsCharacter || usesGameActions || entry!=null || refs.Any(t=>t.FullName=="Decal.Adapter.FilterBase" || t.FullName=="Decal.Adapter.ServiceBase" || t.Namespace=="Decal.Adapter.IDQueue" || t.Namespace.StartsWith("VirindiViewService",StringComparison.Ordinal) ||
                t.Namespace.StartsWith("Decal.Interop",StringComparison.Ordinal) || t.Namespace=="Decal.Filters" ||
                (t.Namespace=="Decal.Adapter.Wrappers" && (t.Name.StartsWith("World",StringComparison.Ordinal) || t.Name=="ViewWrapper")));
        }
        SharedPlugins.InstallDiscovery(peers);
        hasServices |= peers.Length>0;
        var panels=new GameViews(settings);
        if(hasServices)
        {
            if(name=="." || name==".." || name.IndexOfAny(Path.GetInvalidFileNameChars())>=0)
                throw new NotSupportedException("Invalid plugin assembly name.");
            VirindiViewService.Service.Plugin=assembly;
            VirindiViewService.Service.PluginFile=Path.GetFullPath(path);
            Companion.Prepare(name,Path.GetDirectoryName(Path.GetFullPath(path)));
            Legacy.PluginDownloads.Prepare(name,Companion.DirectoryPath);
            if(needsTables) Companion.LoadTables(input);
        }
        bool selectorFilter=(name=="MagFilter" || name=="ThwargFilter") && assembly.GetType(name+".FilterCore")?.BaseType==typeof(FilterBase);
        if(selectorFilter)entry=assembly.GetType(name+".FilterCore");
        bool IsEntry(Type t)=>!t.IsAbstract && (typeof(PluginBase).IsAssignableFrom(t) ||
            typeof(FilterBase).IsAssignableFrom(t) || typeof(ServiceBase).IsAssignableFrom(t));
        var types = !String.IsNullOrEmpty(registeredType) ? new[]{assembly.GetType(registeredType,true)} :
            entry!=null ? new[]{entry} : assembly.GetTypes().Where(IsEntry).ToArray();
        if (types.Length != 1 || !IsEntry(types[0]) || (entry!=null && types[0]!=entry))
            throw new NotSupportedException("Select a registered Decal plugin, filter or service entry point from this DLL.");
        var plugin = (Extension)Activator.CreateInstance(types[0]);
        var core = CoreManager.Current;
        if(name=="ThwargFilter")
            assembly.GetType("MyClasses.VCS_Connector",true).GetMethod("Initialize")
                .Invoke(null,new object[]{new Decal.Adapter.Wrappers.PluginHost(),"ThwargFilter"});
        if(!(plugin is PluginBase))Companion.Frame=()=>{core.IDQueue.Tick();core.Render();};
        var player = core.CharacterFilter;
        Action resized=plugin.Resized;
        Action resetGraphics=plugin is PluginBase graphicsPlugin?(Action)graphicsPlugin.ResetGraphics:null;
        bool hudStopped=false,awaitingRestart=false;
        using(var shared=new SharedPlugins(plugin,peers))
        try
        {
            core.Initialize(plugin,Companion.DirectoryPath ?? Path.GetDirectoryName(path) + Path.DirectorySeparatorChar);
            if(entry!=null && !selectorFilter && VirindiViewService.Service.Views.Count==0)
                throw new InvalidOperationException("The plugin could not initialize its main view. Check the compatibility profile log.");
            bool keyEditor=types[0].FullName=="VirindiHotkeySystem.PluginCore" && name=="VirindiHotkeySystem";
            if(!selectorFilter && (Snapshot.TracksWorld || Snapshot.TracksFellows || readsTrade || readsActionComplete || readsCharacterWire))Output.WriteLine("WIREWANT");
            if(!selectorFilter && (readsChat || core.HasChatListeners || core.HasStatusListeners))Output.WriteLine("CHATWANT");
            if(!selectorFilter && readsIdCompletion)Output.WriteLine("IDWANT");
            if(!selectorFilter && readsRoster)Output.WriteLine("ROSTERWANT");
            if(!selectorFilter && readsRotation)Output.WriteLine("ROTATIONWANT");
            if(!selectorFilter && (readsChatClicks || core.HasClickListeners))Output.WriteLine("CLICKWANT");
            Output.WriteLine(entry!=null?"READY\t"+name:name=="ACPlus"&&types[0].FullName=="ACPlus.PluginCore"?"READY\tACPlus":name=="TreeStats"&&types[0].FullName=="TreeStats.PluginCore"?"READY\tTreeStats":name=="ChaosHelper"&&types[0].FullName=="ChaosHelper.PluginCore"?"READY\tChaosHelper":types[0].FullName=="SSSort.PluginCore"?"READY\tSSSort":
                name=="VirindiReporter"&&types[0].FullName=="VirindiReporter.PluginCore"?"READY\tVirindiReporter":
                name=="VirindiItemTool"&&types[0].FullName=="VirindiItemTool.PluginCore"?"READY\tVIT":name=="VirindiWindowTool"?"READY\tVWT":name==SharedPlugins.Huds?"READY\tHUDS":name==SharedPlugins.Mag?"READY\tMAG":name==SharedPlugins.Target?"READY\tTargetHUD":keyEditor?"READY\tKEYS":hasServices?"READY\tWORLD":"READY");
            shared.Subscribe();
            foreach(string prefix in commands)Output.WriteLine("COMMANDWANT\t"+prefix);
            using(var bindings=new PluginKeyBindings(assembly,keyEditor))
            using(var toolbar=new PluginToolbar())
            {
                Companion.Pump(input,line => {
                    if(awaitingRestart)return;
                    var fields = line.Split('\t');
                    if(DesktopContext.Apply(fields,resized,resetGraphics))return;
                    if(name=="MagTools"&&fields.Length==3&&fields[0]=="MAGCLICK")
                    {if(player.InWorld)core.Mouse(0x201,1,int.Parse(fields[1]),int.Parse(fields[2]));return;}
                    if(name=="MagTools"&&fields.Length==2&&fields[0]=="MAGACCOUNT"){player.AccountName=Decode(fields[1]);return;}
                    if(name=="uTank2" && fields.Length==2 && fields[0]=="MAGTOOLS"){Legacy.MagClient.ToolsOnline=fields[1]=="1";return;}
                    if(selectorFilter && fields[0]=="MAGRESET")
                    {
                        Legacy.MagClient.Receive(new[]{"MAGCLEAR"});
                        Legacy.MagClient.ResetFilter(plugin);
                        plugin=(Extension)Activator.CreateInstance(types[0]);
                        resized=plugin.Resized;
                        core.Initialize(plugin,Companion.DirectoryPath);
                        return;
                    }
                    if(selectorFilter && Legacy.MagClient.Receive(fields))return;
                    if(fields[0]=="CHATMODE"){routeChatOutput=true;return;}
                    if(!selectorFilter && fields.Length==4 && fields[0]=="CLICKQUERY")
                    {
                        bool eaten=player.InWorld && core.Click(Decode(fields[3]),int.Parse(fields[2]));
                        Output.WriteLine("CLICKRESULT\t"+fields[1]+"\t"+(eaten?"1":"0"));return;
                    }
                    if(!selectorFilter && fields.Length==6 && fields[0]=="CHATQUERY")
                    {
                        var text=Decode(fields[5]);
                        int color=Int32.Parse(fields[2]);
                        // 0x30 is AC:Unreal's status-only notice. Retail log type 26 can reach both surfaces.
                        bool chatEaten=player.InWorld && color!=0x30 && core.Chat(text,color,Int32.Parse(fields[4]));
                        bool statusEaten=player.InWorld && fields[3]=="1" && core.Status(text,plugin is PluginBase gamePlugin && gamePlugin.Status(text));
                        Output.WriteLine("CHATRESULT\t"+fields[1]+"\t"+(chatEaten?"1":"0")+"\t"+(statusEaten?"1":"0"));return;
                    }
                    if(fields[0].StartsWith("SHARED",StringComparison.Ordinal))shared.Receive(fields);
                    else if(fields[0]=="HUDART")Decal.Adapter.Wrappers.HudRenderTarget.ReceiveArt(fields);
                    else if(fields[0]=="VIEWS")
                    {
                        if(hudStopped)Output.WriteLine("VIEWSEND");
                        else panels.Publish();
                    }
                    else if(fields[0]=="INPUT"){if(!hudStopped)panels.Input(fields);}
                    else if(fields[0]=="BIND" || fields[0]=="UNBIND" || fields[0]=="CHORD")bindings.Receive(fields);
                    else if(fields[0]=="OPEN" && fields.Length==2)toolbar.Activate(fields[1]);
                    else if (fields[0] == "LOGIN" && fields.Length == 4)
                    {
                        shared.BeginLogin();
                        player.Enter(Int32.Parse(fields[1]), Decode(fields[2]), Decode(fields[3]));
                    }
                    else if (fields[0]=="BEGIN" && fields.Length==4)
                        {
                            shared.BeginLogin();
                            if(hudStopped){core.Initialize(plugin,Companion.DirectoryPath);hudStopped=false;}
                            var character=Decode(fields[2]);var server=Decode(fields[3]);
                            if(name=="uTank2")Companion.RestoreTankMacro(Path.GetDirectoryName(path),Companion.DirectoryPath,character,server);
                            Companion.ResetMovement();Snapshot.Begin();player.Begin(Int32.Parse(fields[1]),character,server);
                        }
                    else if (fields[0]=="ENTER" && player.Id!=0)
                    {
                        Snapshot.Enter();
                        player.Complete();
                        player.Portal(false);
                    }
                    else if (fields[0]=="LOGOFFREQUEST")player.RequestLogoff();
                    else if (fields[0] == "LOGOFF")
                    {
                        Companion.ResetMovement();player.Leave();Snapshot.ResetGroup();shared.EndLogin();
                        // AC+ unhooks its login handler after the first character. Its HUD
                        // manager and timers are process-scoped, as in a fresh retail client.
                        if(name=="ACPlus" && types[0].FullName=="ACPlus.PluginCore")
                        {
                            core.Terminate();hudStopped=awaitingRestart=true;
                            Output.WriteLine("LOGOFFCOMPLETE");
                            return;
                        }
                        // Retail unloads HUDs between characters. Its Login handler
                        // otherwise appends a second set of HUDs and subscriptions.
                        if(name==SharedPlugins.Huds&&!hudStopped)
                        {
                            hudStopped=true;
                            panels.EndSession();
                            core.Terminate();
                        }
                    }
                    else if (fields[0] == "CHAT" && fields.Length == 3 && player.Id != 0)
                        core.Chat(Decode(fields[2]), Int32.Parse(fields[1]));
                    else if(fields[0]=="COMMAND" && fields.Length==2 && player.Id!=0)
                    {
                        string command=Decode(fields[1]);
                        // Eat controls forwarding. Some retail plugins execute their
                        // own commands without setting it (including TreeStats).
                        if(core.HasCommandListener)core.Command(command);
                        else Display("The plugin did not register a chat command handler.");
                    }
                    else if(hasServices && player.Id!=0) Snapshot.Apply(fields);
                    shared.Tick();toolbar.Flush();
                });
            }
        }
        finally
        {
            try { player.Leave(); }
            finally { core.Terminate(); }
        }
    }

    internal static bool IsLocalDll(string path)
    {
        return !String.IsNullOrWhiteSpace(path) && path.Length>=3 && Char.IsLetter(path[0]) && path[1]==':' &&
            (path[2]=='\\'||path[2]=='/') && path.IndexOfAny(Path.GetInvalidPathChars())<0 &&
            path.EndsWith(".dll",StringComparison.OrdinalIgnoreCase);
    }

    static bool preparedTankLooter;
    static PluginLibraries pluginLibraries;
    internal static byte[] PreparePlugin(string path,string expected,out string fingerprint)
    {
        if(!IsLocalDll(path))throw new NotSupportedException("Choose the full path to a local plugin DLL.");
        string file=Path.GetFullPath(path);
        if(!File.Exists(file))throw new FileNotFoundException("This plugin DLL was not found. Use Browse for DLL to locate it.",file);
        byte[] image;
        using(var reader=new BinaryReader(new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read)))
        {
            long length=reader.BaseStream.Length;
            if(length==0 || length>16*1024*1024)throw new NotSupportedException("Choose a nonempty local plugin DLL up to 16 MB.");
            image=reader.ReadBytes((int)length);
            if(image.Length!=length)throw new EndOfStreamException("The DLL could not be read completely.");
        }
        byte[] bound;
        pluginLibraries=null;preparedTankLooter=false;
        using(var meta=Mono.Cecil.ModuleDefinition.ReadModule(new MemoryStream(image,false)))
        {
            if(meta.Assembly==null)throw new NotSupportedException("Choose a managed Decal.Adapter plugin.");
            pluginLibraries=new PluginLibraries(meta.Assembly.Name.Name);
            bound=BindModule(image,false,pluginLibraries,file);
            if(meta.Assembly.Name.Name=="uTank2"){Legacy.TankLooter.Prepare(file);preparedTankLooter=true;}
        }
        using(var sha=SHA256.Create())
        {
            fingerprint=BitConverter.ToString(sha.ComputeHash(image)).Replace("-","");
            string libraries=pluginLibraries.Description;
            if(preparedTankLooter && Legacy.TankLooter.Fingerprint!=null)
                libraries=(libraries==null?"":libraries+"\n")+Legacy.TankLooter.Fingerprint;
            if(libraries!=null)
                fingerprint=BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(fingerprint+"\n"+libraries))).Replace("-","");
        }
        if(expected!=null&&!string.Equals(fingerprint,expected,StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("The saved plugin files have changed. Click Start to use the installed version.");
        return bound;
    }

    internal static string ChooseFile(string[] args,Func<string,string> browse)
    {
        if(args.Length==2)return browse("");
        string hint=Decode(args[3]);
        return args[2]=="--plugin"?hint:browse(hint);
    }

    private static string Browse(string hint)
    {
        using(var dialog=new OpenFileDialog { Title="Choose a Decal plugin DLL",Filter="Managed Decal plugin (*.dll)|*.dll",RestoreDirectory=true })
        {
            if(IsLocalDll(hint))
            {
                string folder=Path.GetDirectoryName(hint);
                if(Directory.Exists(folder))dialog.InitialDirectory=folder;
                dialog.FileName=Path.GetFileName(hint);
            }
            else if(Path.GetFileName(hint)==hint && hint.EndsWith(".dll",StringComparison.OrdinalIgnoreCase))dialog.FileName=hint;
            return dialog.ShowDialog()==DialogResult.OK?dialog.FileName:null;
        }
    }

    [STAThread]
    private static int Main(string[] args)
    {
        int id;
        string expected=null;
        if(args.Length>=6 && args[args.Length-2]=="--saved")
        {
            expected=args[args.Length-1];
            if(expected.Length!=64||!expected.All(Uri.IsHexDigit))return 2;
            Array.Resize(ref args,args.Length-2);
        }
        if((args.Length!=2 && !((args.Length==4 && (args[2]=="--plugin" || args[2]=="--browse")) ||
            (args.Length==6 && (args[2]=="--plugin" || args[2]=="--browse") && args[4]=="--type"))) ||
            args[0]!="--parent" || !Int32.TryParse(args[1],out id))return 2;
        string file=null;
        try
        {
            using(var parent=Process.GetProcessById(id))
            {
                Legacy.MagClient.ParentPid=id;
                parent.Exited+=delegate {Environment.Exit(0);};
                parent.EnableRaisingEvents=true;
                Application.EnableVisualStyles();
                file=ChooseFile(args,Browse);
                if(file==null)return 0;
                using(var input=new StreamReader(Console.OpenStandardInput(),Encoding.ASCII))
                {
                    Legacy.Registry.ReadCatalog(input);
                    var image=PreparePlugin(file,expected,out var fingerprint);
                    Output.WriteLine("PLUGIN\t"+Convert.ToBase64String(Encoding.UTF8.GetBytes(Path.GetFullPath(file)))+"\t"+fingerprint);
                    Run(image,file,input,args.Length==6?Decode(args[5]):null);
                }
            }
            return 0;
        }
        catch(Exception e)
        {
            var load=e as ReflectionTypeLoadException;
            var error=load==null?e.GetBaseException():load.LoaderExceptions.FirstOrDefault()??e;
            string detail=(file==null?"":Path.GetFileName(file)+": ")+error.Message;
            if(detail.Length>1024)detail=detail.Substring(0,1024);
            Output.WriteLine("ERROR\t"+Convert.ToBase64String(Encoding.UTF8.GetBytes(detail)));
            string hint=String.Equals(Path.GetFileName(file),"Decal.dll",StringComparison.OrdinalIgnoreCase) ||
                String.Equals(Path.GetFileName(file),"Decal.Adapter.dll",StringComparison.OrdinalIgnoreCase)?
                "\n\nChoose your plugin DLL. Virindi Tank uses utank2-i.dll and GoArrow uses GoArrow.dll.":"";
            if(expected==null)MessageBox.Show((file==null?"":file+"\n\n")+error.Message+hint,
                "AC:Unreal - Decal plugin unavailable",MessageBoxButtons.OK,MessageBoxIcon.Warning);
            return 1;
        }
    }
}

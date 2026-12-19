using System;
using System.Collections;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Web.Script.Serialization;
using Decal.Adapter;

// The game brokers these records only between helpers belonging to this client.
// All original plugin calls run on their owning STA, never on a pipe reader.
internal sealed partial class SharedPlugins : IDisposable
{
    internal static SharedPlugins Current;
    readonly Assembly assembly;
    readonly string role;
    readonly JavaScriptSerializer json=new JavaScriptSerializer {MaxJsonLength=128*1024};
    object tank;
    readonly object plugin;
    readonly List<KeyValuePair<EventInfo,Delegate>> tankEvents=new List<KeyValuePair<EventInfo,Delegate>>();
    long epoch;
    string last;
    long next;
    string lastError;
    internal const string Tank="uTank2", Items="VirindiItemTool", Huds="VirindiHUDs", Mag="MagTools", Target="TargetHUD";
    internal static readonly string[] Contracts={Tank,Items,"VTClassic"};
    static readonly string[] ProfileNames={"Settings","Nav","Loot","Meta"};
    internal static readonly string[] Settings={"EnableBuffing","EnableCombat","EnableNav","EnableLooting","EnableMeta","FollowAroundCorners","TargetLock"};
    internal readonly Dictionary<string,Dictionary<string,object>> State=new Dictionary<string,Dictionary<string,object>>();

    readonly HashSet<string> subscriptions;
    internal static string[] References(Mono.Cecil.ModuleDefinition module)
    {
        // BindModule redirects supported peers to the adapter. Private library
        // references retain their own assembly scope and must not be forwarded.
        var host=typeof(SharedPlugins).Assembly.GetName().Name;
        var types=module.GetTypeReferences().Where(t=>t.Scope?.Name==host).ToArray();
        return Contracts.Where(id=>types.Any(t=>t.Namespace==id || t.Namespace.StartsWith(id+".",StringComparison.Ordinal))).ToArray();
    }
    internal SharedPlugins(object pluginInstance,string[] peers)
    {
        plugin=pluginInstance;assembly=plugin.GetType().Assembly;role=assembly.GetName().Name;Current=this;
        subscriptions=new HashSet<string>(peers.Select(p=>p=="VTClassic"?Tank:p));
        Companion.Frame+=Tick;
        if(subscriptions.Count!=0)CoreManager.Current.CharacterFilter.LoginComplete+=CharacterReady;
        if(role==Tank)
        {
            foreach(string name in new[]{"ProfileChanged","MacroStateChanged"})
            {
                var changed=plugin.GetType().GetEvent(name);
                if(changed==null)continue;
                var handler=Delegate.CreateDelegate(changed.EventHandlerType,this,nameof(TankChanged));
                changed.AddEventHandler(plugin,handler);
                tankEvents.Add(new KeyValuePair<EventInfo,Delegate>(changed,handler));
            }
        }
    }
    internal void Subscribe()
    {
        foreach(var service in subscriptions)DecalHost.Output.WriteLine("SHAREDWANT\t"+service);
    }
    internal void BeginLogin()
    {
        // PluginInitComplete can be raised again after a character switch.
        // Let consumers reattach before publishing availability at LoginComplete.
        if(subscriptions.Contains(Tank))uTank2.PluginCore.Prepare();
    }
    internal void EndLogin()
    {
        State.Clear();ClearQueries();ClearProfiles();
        if(subscriptions.Contains(Tank))uTank2.PluginCore.PC=null;
    }
    // Read after the original plugin has finished handling the change on its STA.
    void TankChanged(){next=0;}
    void CharacterReady(object sender,EventArgs args)
    {
        // HUDs creates its saved views on Login, before Read can expose the
        // character's state. The broker only sends a snapshot when it changes.
        if(subscriptions.Contains(Tank))uTank2.PluginCore.Update(Read(Tank)!=null);
        if(Read(Items)!=null)VirindiItemTool.PluginCore.Refresh();
    }
    public void Dispose()
    {
        foreach(var entry in tankEvents)entry.Key.RemoveEventHandler(plugin,entry.Value);
        CoreManager.Current.CharacterFilter.LoginComplete-=CharacterReady;
        Companion.Frame-=Tick;ClearQueries();ClearProfiles();if(Current==this)Current=null;
    }
    internal static void InstallDiscovery(string[] peers)
    {
        // Original HUDs checks loaded assembly identities before using its peers.
        // These forwarding assemblies describe the live service contracts; they
        // do not start duplicate vTank or Item Tool instances.
        foreach(var name in peers)
        {
            using(var facade=Mono.Cecil.AssemblyDefinition.CreateAssembly(new Mono.Cecil.AssemblyNameDefinition(name,new Version(1,0,0,99)),name,Mono.Cecil.ModuleKind.Dll))
            using(var stream=new System.IO.MemoryStream())
            {
                var target=facade.MainModule.ImportReference(typeof(SharedPlugins)).Scope;
                facade.MainModule.ExportedTypes.Add(new Mono.Cecil.ExportedType(name,name=="VTClassic"?"LootCore":"PluginCore",facade.MainModule,target){IsForwarder=true,IsPublic=true});
                facade.Write(stream);Assembly.Load(stream.ToArray());
            }
        }
    }
    internal void Tick()
    {
        long now=System.Diagnostics.Stopwatch.GetTimestamp();
        if(now<next)return;
        next=now+System.Diagnostics.Stopwatch.Frequency/5;
        Publish();
    }
    internal void Publish()
    {
        if(role!=Tank&&role!=Items)return;
        var character=CoreManager.Current.CharacterFilter;
        var data=new Dictionary<string,object>{{"player",character.Id},{"online",character.InWorld},{"epoch",epoch}};
        try
        {
            if(role==Tank&&character.InWorld)
            {
                if(tank==null)tank=assembly.GetType("uTank2.PluginCore").GetMethod("ACUnrealSharedInterface").Invoke(null,null);
                data["macro"]=tank.GetType().GetProperty("MacroEnabled").GetValue(tank,null);
                var settings=new Dictionary<string,object>();
                foreach(var name in Settings)settings[name]=Invoke("GetSetting",name);
                data["settings"]=settings;
                // Report only the active profile names from the running relay.
                // Older vTank builds may not implement every profile getter.
                foreach(var profile in ProfileNames)
                {
                    var getter=tank.GetType().GetMethod("Get"+profile+"Profile",Type.EmptyTypes);
                    if(getter==null)continue;
                    try{data[profile]=System.IO.Path.GetFileName(getter.Invoke(tank,null) as string);}
                    catch(TargetInvocationException){ /* Profile service still initializing. */ }
                }
            }
            if(role==Items&&character.InWorld)
            {
                data["activity"]=Convert.ToInt32(assembly.GetType("VirindiItemTool.PluginCore").GetProperty("ActivityState").GetValue(null,null));
                var entries=new List<object>();
                var list=assembly.GetType("VirindiItemTool.PluginCore").GetMethod("GetCompsList").Invoke(null,null) as IEnumerable;
                if(list!=null)foreach(var entry in list)
                {
                    if(entries.Count>=512)break;
                    var t=entry.GetType();var row=new Dictionary<string,object>();
                    foreach(var f in new[]{"Name","Icon","IconUnderlay","IconOverlay"})row[f]=t.GetField(f).GetValue(entry);
                    entries.Add(row);
                }
                data["components"]=entries;
            }
            string serialized=json.Serialize(data);
            if(serialized!=last){last=serialized;DecalHost.Output.WriteLine("SHAREDSTATE\t"+role+"\t"+Encode(serialized));}
        }
        catch(TargetInvocationException ex)
        {string message=ex.GetBaseException().Message;if(message!=lastError){lastError=message;DecalHost.Display("Shared plugin service: "+message);}}
    }
    static string Encode(string value){return Convert.ToBase64String(Encoding.UTF8.GetBytes(value));}
    object Invoke(string method,params object[] args)
    {
        var types=args.Select(a=>a.GetType()).ToArray();
        return tank.GetType().GetMethod(method,types).Invoke(tank,args);
    }
    internal void Receive(string[] f)
    {
        if(f.Length==2&&f[0]=="SHAREDSESSION"&&long.TryParse(f[1],out var generation))
        {epoch=generation;last=null;State.Clear();ClearQueries();ClearProfiles();return;}
        if(f[0]=="SHAREDQUERY"){ReceiveQuery(f);return;}
        if(f.Length==2&&f[0]=="SHAREDERROR")
        {
            DecalHost.Display(DecalHost.Decode(f[1]));
            if(subscriptions.Contains(Tank))uTank2.PluginCore.NotifyConsumers();
            return;
        }
        if(f.Length==4&&f[0]=="SHAREDSTATE"&&subscriptions.Contains(f[1]))
        {
            if(f[1]!=Tank&&f[1]!=Items)return;
            var data=json.Deserialize<Dictionary<string,object>>(DecalHost.Decode(f[3]));
            data["provider"]=f[2];State[f[1]]=data;
            if(f[1]==Tank)
            {
                if(CoreManager.Current.CharacterFilter.InWorld)uTank2.PluginCore.Update(Read(Tank)!=null);
            }
            else VirindiItemTool.PluginCore.Refresh();
            return;
        }
        if(f.Length!=3||f[0]!="SHAREDCALL"||role!=Tank)return;
        var player=CoreManager.Current.CharacterFilter;
        if(!player.InWorld||f[1]!=player.Id.ToString())return;
        var call=json.Deserialize<Dictionary<string,object>>(DecalHost.Decode(f[2]));
        if(!call.TryGetValue("epoch",out var supplied)||Convert.ToInt64(supplied)!=epoch)return;
        string op=(string)call["op"];
        try
        {
            Publish();
            switch(op)
            {
                case "SetSetting":
                    string setting=(string)call["name"];
                    if(!Settings.Contains(setting))return;
                    Invoke(op,setting,(bool)call["value"]);break;
                case "MacroEnabled":tank.GetType().GetProperty(op).SetValue(tank,(bool)call["value"],null);break;
                case "ShowMainUI":case "ForceBuff":case "CancelForceBuff":case "NavRouteClear":Invoke(op);break;
                case "LoadNavProfile":Invoke(op,(string)call["name"]);break;
                case "NavSetFollowTarget":Invoke(op,Convert.ToInt32(call["id"]),(string)call["name"]);break;
                default:return;
            }
            Publish();
        }
        catch(Exception ex){DecalHost.Display("MiniRemote: "+ex.GetBaseException().Message);}
    }
    internal Dictionary<string,object> Read(string service)
    {
        if(CoreManager.Current.CharacterFilter.InWorld&&State.TryGetValue(service,out var data)&&data.TryGetValue("online",out var online)&&(bool)online&&
            Convert.ToInt32(data["player"])==CoreManager.Current.CharacterFilter.Id)return data;
        return null;
    }
    internal void Call(string op,params object[] args)
    {
        var state=Read(Tank);
        if(state==null)
        {
            DecalHost.Display("Start Virindi Tank for this character to use MiniRemote.");
            if(subscriptions.Contains(Tank))uTank2.PluginCore.NotifyConsumers();
            return;
        }
        var request=new Dictionary<string,object>{{"op",op},{"epoch",state["epoch"]}};
        for(int i=0;i<args.Length;i+=2)request[(string)args[i]]=args[i+1];
        DecalHost.Output.WriteLine("SHAREDCALL\t"+state["provider"]+"\t"+CoreManager.Current.CharacterFilter.Id+"\t"+Encode(json.Serialize(request)));
    }
}

// Binary-compatible peer contracts for managed consumers. The actual
// vTank assembly keeps its own types and executes all mutations in its host.
namespace uTank2
{
    [Flags] public enum eExternalsPermissionLevel {None=0,ReadSettings=1,WriteSettings=2,FullUnderlying=4,LogicObject=8}
    public partial class PluginCore
    {
        // Early startup may attach event listeners before the first session
        // snapshot. Preserve those listeners across provider stops/restarts.
        static readonly PluginCore proxy=new PluginCore();
        public static PluginCore PC=proxy;
        internal static void Prepare(){PC=proxy;}
        internal static void Update(bool available){PC=available?proxy:null;NotifyConsumers();}
        // A cached relay still needs a repaint after a failed offline click.
        internal static void NotifyConsumers(){proxy.Refresh();}
        public delegate void EmptyDelegate();
        public event EmptyDelegate ProfileChanged,MacroStateChanged;
        public cExternalInterfaceTrustedRelay GetExternalInterface(string signature,string key){return new cExternalInterfaceTrustedRelay();}
        internal void Refresh(){ProfileChanged?.Invoke();MacroStateChanged?.Invoke();}
        static string Profile(string key)
        {
            var data=SharedPlugins.Current?.Read(SharedPlugins.Tank);
            return data!=null && data.TryGetValue(key,out var value)?value as string??"":"";
        }
        // Some consumers reflect the non-public members that back the public relay.
        internal bool MacroEnabled=>new cExternalInterfaceTrustedRelay().MacroEnabled;
        internal string at()=>Profile("Settings");
        internal string ar()=>Profile("Nav");
        internal string al()=>Profile("Loot");
        internal string av()=>Profile("Meta");
        public class cExternalInterfaceTrustedRelay
        {
            public string GetSettingsProfile()=>Profile("Settings");
            public string GetNavProfile()=>Profile("Nav");
            public string GetLootProfile()=>Profile("Loot");
            public string GetMetaProfile()=>Profile("Meta");
            public eExternalsPermissionLevel PermissionLevel {get{return eExternalsPermissionLevel.ReadSettings|eExternalsPermissionLevel.WriteSettings|eExternalsPermissionLevel.FullUnderlying;}}
            public object GetSetting(string name)
            {
                var data=SharedPlugins.Current?.Read(SharedPlugins.Tank);
                if(data!=null&&data.TryGetValue("settings",out var settings)&&((Dictionary<string,object>)settings).TryGetValue(name,out var value))return value;
                return false;
            }
            public void SetSetting(string name,bool value){SharedPlugins.Current?.Call("SetSetting","name",name,"value",value);}
            public bool MacroEnabled
            {
                get{var data=SharedPlugins.Current?.Read(SharedPlugins.Tank);return data!=null&&(bool)data["macro"];}
                set{SharedPlugins.Current?.Call("MacroEnabled","value",value);}
            }
            public void ShowMainUI(){SharedPlugins.Current?.Call("ShowMainUI");}
            public void ForceBuff(){SharedPlugins.Current?.Call("ForceBuff");}
            public void CancelForceBuff(){SharedPlugins.Current?.Call("CancelForceBuff");}
            public void LoadNavProfile(string name){SharedPlugins.Current?.Call("LoadNavProfile","name",name);}
            public void NavRouteClear(){SharedPlugins.Current?.Call("NavRouteClear");}
            public void NavSetFollowTarget(int id,string name){SharedPlugins.Current?.Call("NavSetFollowTarget","id",id,"name",name);}
        }
    }
}
// Legacy reflection path for vTank's boolean option reader (f3.e(name).c()).
internal static class f3
{
    internal static Setting e(string name)=>new Setting(name);
    internal sealed class Setting
    {
        readonly string name;
        internal Setting(string name){this.name=name;}
        internal bool c()=>new uTank2.PluginCore.cExternalInterfaceTrustedRelay().GetSetting(name) is bool enabled && enabled;
    }
}
namespace VirindiItemTool.Windows
{
    public class PublicComponentInfoEntry {public string Name;public int Icon,IconUnderlay,IconOverlay;}
}
namespace VirindiItemTool
{
    public partial class PluginCore
    {
        public delegate void delCompsListChanged();
        public static event delCompsListChanged CompsListChanged;
        internal static void Refresh(){CompsListChanged?.Invoke();RefreshActivity();}
        public static ReadOnlyCollection<Windows.PublicComponentInfoEntry> GetCompsList()
        {
            var result=new List<Windows.PublicComponentInfoEntry>();
            var state=SharedPlugins.Current?.Read(SharedPlugins.Items);
            if(state!=null&&state.TryGetValue("components",out var value))foreach(Dictionary<string,object> entry in (IEnumerable)value)
                result.Add(new Windows.PublicComponentInfoEntry {Name=(string)entry["Name"],Icon=Convert.ToInt32(entry["Icon"]),
                    IconUnderlay=Convert.ToInt32(entry["IconUnderlay"]),IconOverlay=Convert.ToInt32(entry["IconOverlay"])});
            return result.AsReadOnly();
        }
    }
}

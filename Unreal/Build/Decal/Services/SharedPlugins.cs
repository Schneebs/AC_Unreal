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
    internal static readonly string[] Settings={"EnableBuffing","EnableCombat","EnableNav","EnableLooting","EnableMeta","FollowAroundCorners","TargetLock"};
    internal readonly Dictionary<string,Dictionary<string,object>> State=new Dictionary<string,Dictionary<string,object>>();

    internal SharedPlugins(object pluginInstance)
    {
        plugin=pluginInstance;assembly=plugin.GetType().Assembly;role=assembly.GetName().Name;Current=this;
        Companion.Frame+=Tick;
        if(role==Huds||role==Mag)CoreManager.Current.CharacterFilter.LoginComplete+=CharacterReady;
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
    // Read after the original plugin has finished handling the change on its STA.
    void TankChanged(){next=0;}
    void CharacterReady(object sender,EventArgs args)
    {
        // HUDs creates its saved views on Login, before Read can expose the
        // character's state. The broker only sends a snapshot when it changes.
        if(Read(Tank)!=null)uTank2.PluginCore.PC.Refresh();
        if(Read(Items)!=null)VirindiItemTool.PluginCore.Refresh();
    }
    public void Dispose()
    {
        foreach(var entry in tankEvents)entry.Key.RemoveEventHandler(plugin,entry.Value);
        CoreManager.Current.CharacterFilter.LoginComplete-=CharacterReady;
        Companion.Frame-=Tick;ClearQueries();ClearProfiles();if(Current==this)Current=null;
    }
    internal static void InstallDiscovery()
    {
        // Original HUDs checks loaded assembly identities before using its peers.
        // These forwarding assemblies describe the live service contracts; they
        // do not start duplicate vTank or Item Tool instances.
        foreach(var name in new[]{Tank,Items,"VTClassic"})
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
            if(role==Huds)uTank2.PluginCore.PC.Refresh();
            return;
        }
        if(f.Length==4&&f[0]=="SHAREDSTATE"&&(role==Huds||role==Mag||role==Target))
        {
            if(f[1]!=Tank&&f[1]!=Items)return;
            var data=json.Deserialize<Dictionary<string,object>>(DecalHost.Decode(f[3]));
            data["provider"]=f[2];State[f[1]]=data;
            if(f[1]==Tank)uTank2.PluginCore.PC.Refresh();else VirindiItemTool.PluginCore.Refresh();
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
            if(role==Huds)uTank2.PluginCore.PC.Refresh();
            return;
        }
        var request=new Dictionary<string,object>{{"op",op},{"epoch",state["epoch"]}};
        for(int i=0;i<args.Length;i+=2)request[(string)args[i]]=args[i+1];
        DecalHost.Output.WriteLine("SHAREDCALL\t"+state["provider"]+"\t"+CoreManager.Current.CharacterFilter.Id+"\t"+Encode(json.Serialize(request)));
    }
}

// Binary-compatible peer contracts used only by the HUDs binding. The actual
// vTank assembly keeps its own types and executes all mutations in its host.
namespace uTank2
{
    [Flags] public enum eExternalsPermissionLevel {None=0,ReadSettings=1,WriteSettings=2,FullUnderlying=4,LogicObject=8}
    public partial class PluginCore
    {
        public static readonly PluginCore PC=new PluginCore();
        public delegate void EmptyDelegate();
        public event EmptyDelegate ProfileChanged,MacroStateChanged;
        public cExternalInterfaceTrustedRelay GetExternalInterface(string signature,string key){return new cExternalInterfaceTrustedRelay();}
        internal void Refresh(){ProfileChanged?.Invoke();MacroStateChanged?.Invoke();}
        public class cExternalInterfaceTrustedRelay
        {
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

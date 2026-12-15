using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Web.Script.Serialization;
using Decal.Adapter;

internal sealed partial class SharedPlugins
{
    sealed class Reply {internal string Provider,Body;internal readonly ManualResetEventSlim Ready=new ManualResetEventSlim();}
    readonly Dictionary<string,Reply> queries=new Dictionary<string,Reply>();
    sealed class Profile {internal object Looter;internal string File;internal MemoryStream Upload;}
    readonly Dictionary<string,Profile> profiles=new Dictionary<string,Profile>();
    internal static bool TryReceiveResult(string line)
    {
        if(!line.StartsWith("SHAREDRESULT\t",StringComparison.Ordinal))return false;
        var self=Current;var f=line.Split('\t');
        if(self!=null&&f.Length==4)lock(self.queries)
            if(self.queries.TryGetValue(f[2],out var reply)&&reply.Provider==f[1]){reply.Body=f[3];reply.Ready.Set();}
        return true;
    }
    void ClearQueries(){lock(queries){foreach(var reply in queries.Values)reply.Ready.Set();queries.Clear();}}
    internal Dictionary<string,object> Query(string service,string op,params object[] args)
    {
        var state=Read(service);
        if(state==null)throw new InvalidOperationException("Start "+(service==Tank?"Virindi Tank":"Virindi Item Tool")+" for this character to use this MagTools feature.");
        var request=new Dictionary<string,object>{{"op",op},{"epoch",state["epoch"]}};
        for(int i=0;i<args.Length;i+=2)request[(string)args[i]]=args[i+1];
        string id=Guid.NewGuid().ToString("N");var reply=new Reply {Provider=(string)state["provider"]};
        lock(queries)queries.Add(id,reply);
        try
        {
            DecalHost.Output.WriteLine("SHAREDQUERY\t"+reply.Provider+"\t"+CoreManager.Current.CharacterFilter.Id+"\t"+id+"\t"+Encode(json.Serialize(request)));
            // Only the helper waits. Its pipe reader accepts replies without
            // reentering plugin callbacks; the game's UI thread never waits here.
            if(!DecalPipeInput.WaitForReply(reply.Ready,2000))throw new InvalidOperationException(service+" did not answer "+op+" within two seconds.");
            if(reply.Body==null)throw new InvalidOperationException("The plugin session ended while waiting for "+service+" to answer "+op+".");
            var result=json.Deserialize<Dictionary<string,object>>(DecalHost.Decode(reply.Body));
            if(result.TryGetValue("error",out var error))throw new InvalidOperationException((string)error);
            return result;
        }
        finally{lock(queries)queries.Remove(id);reply.Ready.Dispose();}
    }
    internal void ReceiveQuery(string[] f)
    {
        if(f.Length!=5||(role!=Tank&&role!=Items)||!Guid.TryParseExact(f[3],"N",out _)||
            !int.TryParse(f[1],out var caller)||caller<=0||!long.TryParse(f[2],out var callerEpoch)||callerEpoch<0)return;
        var response=new Dictionary<string,object>{{"epoch",epoch}};
        try
        {
            var request=json.Deserialize<Dictionary<string,object>>(DecalHost.Decode(f[4]));
            if(!CoreManager.Current.CharacterFilter.InWorld||Convert.ToInt64(request["epoch"])!=epoch)
                throw new InvalidOperationException("The shared plugin changed characters; retry after login.");
            string op=(string)request["op"];
            if(role==Items)
            {
                if(op!="BeginSellBuy")throw new InvalidOperationException("Unknown Item Tool service operation.");
                response["accepted"]=assembly.GetType("VirindiItemTool.PluginCore").GetMethod(op).Invoke(null,
                    new object[]{(string)request["sell"],(string)request["buy"],Convert.ToInt32(request["count"])});
            }
            else
            {
                var coreType=assembly.GetType("uTank2.PluginCore");
                var core=coreType.GetField("PC").GetValue(null);
                if(core==null)throw new InvalidOperationException("Virindi Tank is still initializing.");
                string key=null;
                if(request.TryGetValue("profile",out var token))
                {
                    if(!Guid.TryParseExact((string)token,"N",out _))throw new InvalidDataException("Invalid shared profile identity.");
                    key=f[1]+"-"+f[2]+"-"+token;
                }
                if(op=="LoadLootProfile")
                {
                    PruneProfiles(caller,callerEpoch);
                    if(profiles.Count>=32&&!profiles.ContainsKey(key))throw new InvalidOperationException("Too many shared loot profiles.");
                    var bytes=Convert.FromBase64String((string)request["bytes"]);
                    int offset=Convert.ToInt32(request["offset"]);
                    if(bytes.Length>32768||offset<0||offset+bytes.Length>4*1024*1024)throw new InvalidDataException("Invalid shared loot profile chunk.");
                    if(offset==0)
                    {
                        RemoveProfile(key);
                        string directory=Path.Combine(Companion.DirectoryPath,".shared-loot");Directory.CreateDirectory(directory);
                        profiles.Add(key,new Profile {File=Path.Combine(directory,key+".utl"),Looter=Legacy.TankLooter.CreateProfile(),Upload=new MemoryStream()});
                    }
                    var profile=profiles[key];
                    if(profile.Upload==null||profile.Upload.Length!=offset)throw new InvalidDataException("Shared loot profile chunks arrived out of order.");
                    profile.Upload.Write(bytes,0,bytes.Length);
                    if((bool)request["final"])
                    {
                        File.WriteAllBytes(profile.File,profile.Upload.ToArray());profile.Upload.Dispose();profile.Upload=null;
                        if(!(bool)request["create"]&&!Legacy.TankLooter.ValidateProfile(profile.Looter,profile.File))
                        {RemoveProfile(key);throw new InvalidDataException("The MagTools loot profile could not be read by Classic Looter.");}
                        profile.Looter.GetType().GetMethod("LoadProfile").Invoke(profile.Looter,new object[]{profile.File,(bool)request["create"]});
                    }
                }
                else if(op=="UnloadLootProfile")RemoveProfile(key);
                else if(op=="MonsterDamageType")
                {
                    var item=coreType.GetMethod("FWorldTracker_GetWithID").Invoke(core,new object[]{Convert.ToInt32(request["id"])});
                    response["element"]=item==null?(int)uTank2.eDamageElement.Auto:
                        Convert.ToInt32(coreType.GetMethod("FMonsterList_QueryFinalDamageType").Invoke(core,new[]{item}));
                }
                else if(op=="AutoDamageElements")
                {
                    var elements=(System.Collections.IEnumerable)coreType.GetMethod("FGameInfo_QueryAutoDamageElementList").Invoke(core,new[]{request["name"]});
                    response["elements"]=elements.Cast<object>().Select(Convert.ToInt32).ToArray();
                }
                else if(op=="Classify"||op=="ProfileClassify")
                {
                    int id=Convert.ToInt32(request["id"]);
                    bool vendor=request.TryGetValue("vendor",out var v)&&(bool)v;
                    bool needsOnly=request.TryGetValue("needsOnly",out var probe)&&(bool)probe;
                    var item=coreType.GetMethod(vendor?"FWorldTracker_GetWithVendorObjectTemplateID":"FWorldTracker_GetWithID").Invoke(core,new object[]{id});
                    response["valid"]=item!=null;response["needs"]=false;
                    if(item!=null)
                    {
                        object decision=null;
                        bool needs;
                        if(op=="Classify")
                        {
                            needs=(bool)coreType.GetMethod("FLootPluginQueryNeedsID").Invoke(core,new object[]{id});
                            if(!needs&&!needsOnly)decision=coreType.GetMethod("FLootPluginClassifyImmediate").Invoke(core,new object[]{id});
                        }
                        else
                        {
                            if(!profiles.TryGetValue(key,out var profile))throw new InvalidOperationException("Reload the MagTools loot profile after restarting Virindi Tank.");
                            var t=profile.Looter.GetType();
                            needs=(bool)t.GetMethod("DoesPotentialItemNeedID").Invoke(profile.Looter,new[]{item});
                            if(!needs&&!needsOnly)decision=t.GetMethod("GetLootDecision").Invoke(profile.Looter,new[]{item});
                        }
                        response["needs"]=needs;
                        if(decision!=null)
                        {
                            var type=decision.GetType();
                            response["action"]=Convert.ToInt32(type.GetProperty("SimpleAction").GetValue(decision,null));
                            response["data"]=type.GetProperty("Data1").GetValue(decision,null);
                            response["rule"]=type.GetProperty("RuleName").GetValue(decision,null);
                        }
                    }
                }
                else throw new InvalidOperationException("Unknown vTank service operation.");
            }
        }
        catch(Exception ex){response["error"]=ex.GetBaseException().Message;}
        DecalHost.Output.WriteLine("SHAREDRESULT\t"+f[1]+"\t"+f[2]+"\t"+f[3]+"\t"+Encode(json.Serialize(response)));
        Publish();
    }
    void RemoveProfile(string key)
    {
        if(key==null||!profiles.TryGetValue(key,out var profile))return;
        profiles.Remove(key);
        profile.Upload?.Dispose();
        try{profile.Looter.GetType().GetMethod("UnloadProfile").Invoke(profile.Looter,null);}
        finally{if(File.Exists(profile.File))File.Delete(profile.File);}
    }
    void ClearProfiles(){foreach(var key in profiles.Keys.ToArray())try{RemoveProfile(key);}catch(Exception ex){DecalHost.Display("Shared loot profile: "+ex.GetBaseException().Message);}}
    void PruneProfiles(int caller,long generation)
    {
        foreach(var key in profiles.Keys.ToArray())
        {
            var parts=key.Split('-');int pid=int.Parse(parts[0]);
            bool remove=pid==caller&&long.Parse(parts[1])!=generation;
            if(!remove)try{using(var process=System.Diagnostics.Process.GetProcessById(pid))remove=process.HasExited;}
                catch(ArgumentException){remove=true;}
            if(remove)RemoveProfile(key);
        }
    }
}

namespace uTank2
{
    public enum eDamageElement {Pierce,Bludgeon,Slash,Acid,Lightning,Cold,Fire,Harm,Auto,Void,DrainAuto,Prismatic,Random,Fists,LISTEDTYPES_END,None=98,Physical,PrismaticDatabaseEntryOld,PAuto}
    public enum eLootAction {NoLoot,Keep,Salvage,Sell,Read,User1,User2,User3,User4,User5,KeepUpTo,ManaStone,ManaTank}
    public partial class PluginCore
    {
        public delegate void delFLootPluginClassifyCallback(int obj,LootPlugins.LootAction result,bool getsuccess);
        public bool FLootPluginQueryNeedsID(int obj){return (bool)SharedPlugins.Current.Query(SharedPlugins.Tank,"Classify","id",obj,"needsOnly",true)["needs"];}
        public LootPlugins.LootAction FLootPluginClassifyImmediate(int obj){return LootPlugins.LootAction.From(SharedPlugins.Current.Query(SharedPlugins.Tank,"Classify","id",obj));}
        public void FLootPluginClassifyCallback(int obj,delFLootPluginClassifyCallback callback)
        {
            var service=SharedPlugins.Current;
            var initial=service.Query(SharedPlugins.Tank,"Classify","id",obj);
            if(!(bool)initial["valid"]||!(bool)initial["needs"])
            {callback(obj,LootPlugins.LootAction.From(initial),(bool)initial["valid"]);return;}
            var state=service.Read(SharedPlugins.Tank);
            string provider=(string)state["provider"];long generation=Convert.ToInt64(state["epoch"]);
            int player=CoreManager.Current.CharacterFilter.Id;
            var expires=DateTime.UtcNow.AddSeconds(15);
            var nextCheck=DateTime.MinValue;
            Action poll=null;
            poll=()=>{
                var current=service.Read(SharedPlugins.Tank);
                bool available=SharedPlugins.Current==service&&CoreManager.Current.CharacterFilter.Id==player&&current!=null&&
                    (string)current["provider"]==provider&&Convert.ToInt64(current["epoch"])==generation;
                var item=CoreManager.Current.WorldFilter[obj];
                if(available&&item!=null&&!item.HasIdData&&DateTime.UtcNow<expires)return;
                if(available&&item!=null&&DateTime.UtcNow<nextCheck)return;
                var decision=LootPlugins.LootAction.NoLoot;bool success=false;
                if(available&&item!=null)try{
                    var result=service.Query(SharedPlugins.Tank,"Classify","id",obj);
                    // Each helper consumes its own ordered snapshot. Allow the
                    // provider to receive an appraisal just delivered locally.
                    if((bool)result["valid"]&&(bool)result["needs"]&&DateTime.UtcNow<expires)
                    {nextCheck=DateTime.UtcNow.AddMilliseconds(200);return;}
                    decision=LootPlugins.LootAction.From(result);success=(bool)result["valid"]&&!(bool)result["needs"];
                }
                    catch{ /* Report a failed classification once, never invent a loot decision. */ }
                Companion.Frame-=poll;
                callback(obj,decision,success);
            };
            Companion.Frame+=poll;CoreManager.Current.IDQueue.AddToQueue(obj);poll();
        }
        public LootPlugins.GameItemInfo FWorldTracker_GetWithID(int id){return CoreManager.Current.WorldFilter[id]==null?null:new LootPlugins.GameItemInfo(id,false);}
        public eDamageElement FMonsterList_QueryFinalDamageType(LootPlugins.GameItemInfo item)
        {
            var service=SharedPlugins.Current;
            if(item==null||service?.Read(SharedPlugins.Tank)==null)return eDamageElement.Auto;
            return (eDamageElement)Convert.ToInt32(service.Query(SharedPlugins.Tank,"MonsterDamageType","id",item.Id)["element"]);
        }
        public System.Collections.ObjectModel.ReadOnlyCollection<eDamageElement> FGameInfo_QueryAutoDamageElementList(string name)
        {
            var service=SharedPlugins.Current;
            if(service?.Read(SharedPlugins.Tank)==null)return Array.AsReadOnly(Array.Empty<eDamageElement>());
            var values=(System.Collections.IEnumerable)service.Query(SharedPlugins.Tank,"AutoDamageElements","name",name)["elements"];
            return Array.AsReadOnly(values.Cast<object>().Select(v=>(eDamageElement)Convert.ToInt32(v)).ToArray());
        }
        public LootPlugins.GameItemInfo FWorldTracker_GetWithVendorObjectTemplateID(int id){return CoreManager.Current.WorldFilter.OpenVendor?[id]==null?null:new LootPlugins.GameItemInfo(id,true);}
    }
}
namespace uTank2.LootPlugins
{
    public class GameItemInfo
    {
        public int Id {get;}
        internal bool Vendor {get;}
        internal GameItemInfo(int id,bool vendor){Id=id;Vendor=vendor;}
    }
    public class LootAction
    {
        public eLootAction SimpleAction {get;private set;}
        public int Data1 {get;private set;}
        public string RuleName {get;set;}="";
        public bool IsNoLoot=>SimpleAction==eLootAction.NoLoot;
        public bool IsKeep=>SimpleAction==eLootAction.Keep;
        public bool IsSalvage=>SimpleAction==eLootAction.Salvage;
        public bool IsSell=>SimpleAction==eLootAction.Sell;
        public bool IsKeepUpTo=>SimpleAction==eLootAction.KeepUpTo;
        public static LootAction NoLoot=>new LootAction();
        internal static LootAction From(Dictionary<string,object> data)=>data.ContainsKey("action")?
            new LootAction {SimpleAction=(eLootAction)Convert.ToInt32(data["action"]),Data1=Convert.ToInt32(data["data"]),RuleName=(string)data["rule"]}:NoLoot;
    }
    public abstract class LootPluginBase
    {
        public abstract void LoadProfile(string filename,bool newprofile);
        public abstract void UnloadProfile();
        public abstract bool DoesPotentialItemNeedID(GameItemInfo item);
        public abstract LootAction GetLootDecision(GameItemInfo item);
    }
}
namespace VTClassic
{
    public class LootCore : uTank2.LootPlugins.LootPluginBase
    {
        readonly string id=Guid.NewGuid().ToString("N");
        public override void LoadProfile(string filename,bool newprofile)
        {
            var bytes=newprofile?System.Text.Encoding.UTF8.GetBytes("UTL\n1\n0\n"):File.ReadAllBytes(filename);
            if(bytes.Length>4*1024*1024)throw new InvalidDataException("Loot profile exceeds 4 MiB.");
            for(int offset=0;offset<Math.Max(1,bytes.Length);offset+=32768)
            {
                int count=Math.Min(32768,bytes.Length-offset);
                SharedPlugins.Current.Query(SharedPlugins.Tank,"LoadLootProfile","profile",id,"bytes",Convert.ToBase64String(bytes,offset,count),
                    "offset",offset,"final",offset+count==bytes.Length,"create",newprofile);
            }
        }
        public override void UnloadProfile(){SharedPlugins.Current.Query(SharedPlugins.Tank,"UnloadLootProfile","profile",id);}
        Dictionary<string,object> Query(uTank2.LootPlugins.GameItemInfo item,bool needsOnly=false)=>SharedPlugins.Current.Query(SharedPlugins.Tank,"ProfileClassify","profile",id,"id",item.Id,"vendor",item.Vendor,"needsOnly",needsOnly);
        public override bool DoesPotentialItemNeedID(uTank2.LootPlugins.GameItemInfo item)=>(bool)Query(item,true)["needs"];
        public override uTank2.LootPlugins.LootAction GetLootDecision(uTank2.LootPlugins.GameItemInfo item)=>uTank2.LootPlugins.LootAction.From(Query(item));
    }
}
namespace VirindiItemTool
{
    public partial class PluginCore
    {
        public enum ePluginActivityState {Idle,HandingItem,SellingBuying}
        public delegate void delActivityStateChanged(ePluginActivityState newstate);
        public static event delActivityStateChanged ActivityStateChanged;
        static ePluginActivityState previous;
        public static ePluginActivityState ActivityState
        {
            get{var state=SharedPlugins.Current?.Read(SharedPlugins.Items);return state!=null&&state.TryGetValue("activity",out var activity)?(ePluginActivityState)Convert.ToInt32(activity):ePluginActivityState.Idle;}
        }
        internal static void RefreshActivity(){var state=ActivityState;if(state!=previous){previous=state;ActivityStateChanged?.Invoke(state);}}
        public static bool BeginSellBuy(string sellitem,string buyitem,int maxbuycount)=>
            (bool)SharedPlugins.Current.Query(SharedPlugins.Items,"BeginSellBuy","sell",sellitem,"buy",buyitem,"count",maxbuycount)["accepted"];
    }
}

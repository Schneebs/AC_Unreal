using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using Decal.Adapter;
using Decal.Adapter.Wrappers;
namespace Decal.Interop.Input
{
    public delegate void ITimerEvents_TimeoutEventHandler(Timer timer);
    public interface Timer {bool Running {get;} void Start(int interval); void Stop();}
    public class TimerClass : Timer,IDisposable
    {
        private readonly System.Windows.Forms.Timer clock=new System.Windows.Forms.Timer();
        public event ITimerEvents_TimeoutEventHandler Timeout;
        public TimerClass(){clock.Tick+=(s,e)=>Timeout?.Invoke(this);}
        public void Start(int interval){clock.Interval=Math.Max(1,interval);clock.Start();}
        public bool Running {get{return clock.Enabled;}}
        public void Stop(){clock.Stop();}
        public void Dispose(){clock.Dispose();}
    }
}
namespace Decal.Interop.Core
{
    public delegate void IACHooksEvents_RenderPreUIEventHandler();
    public delegate void IACHooksEvents_StatusTextInterceptEventHandler(string text,ref bool eat);
    public interface IACHooks {float ObjectHeight(int id);int GetPhysicsObjectPtr(int id);}
    public interface IACHooksEvents_Event {event IACHooksEvents_RenderPreUIEventHandler RenderPreUI;event IACHooksEvents_StatusTextInterceptEventHandler StatusTextIntercept;}
    public interface ACHooks : IACHooks,IACHooksEvents_Event {}
    public interface IPluginSite2 {ACHooks Hooks {get;}}
    internal sealed class Site : IPluginSite2,ACHooks
    {
        public ACHooks Hooks {get{return this;}}
        public float ObjectHeight(int id)=>CoreManager.Current.WorldFilter[id]?.Height??0f;
        // Same semantics as HooksWrapper.PhysicsObject. No retail memory exists in this process.
        public int GetPhysicsObjectPtr(int id)=>0;
        public event IACHooksEvents_RenderPreUIEventHandler RenderPreUI;
        public event IACHooksEvents_StatusTextInterceptEventHandler StatusTextIntercept;
        internal bool Status(string text){bool eat=false;StatusTextIntercept?.Invoke(text,ref eat);return eat;}
        internal void Frame(){CoreManager.Current.IDQueue.Tick();RenderPreUI?.Invoke();CoreManager.Current.Render();}
    }
}
namespace Decal.Interop.Filters
{
    public enum eSkillID {}
    public enum eTrainingType {eTrainUnusable,eTrainUntrained,eTrainTrained,eTrainSpecialized}
    public interface ISkillInfo {int Base {get;} int Buffed {get;} string Name {get;} eTrainingType Training {get;}}
    public enum eAttributeID {eAttrStrength=1,eAttrEndurance,eAttrQuickness,eAttrCoordination,eAttrFocus,eAttrSelf,eAttrNULL=255}
    public interface IAttributeInfo {string Name {get;} int Base {get;} int Buffed {get;} int Creation {get;} int Exp {get;}}
    public class AttributeInfo : IAttributeInfo
    {
        readonly AttributeInfoWrapper data;
        internal AttributeInfo(AttributeInfoWrapper data){this.data=data;}
        public string Name=>data.Name;
        public int Base=>data.Base;
        public int Buffed=>data.Buffed;
        public int Creation=>data.Creation;
        public int Exp=>data.Exp;
    }
    public interface ICharacterStats {SkillInfo get_Skill(eSkillID id);AttributeInfo get_Attribute(eAttributeID id);}
    public class SkillInfo : ISkillInfo
    {
        public int Base {get;internal set;} public int Buffed {get;internal set;}
        public string Name {get;internal set;} public eTrainingType Training {get;internal set;}
    }
    public class CharacterStats : ICharacterStats
    {
        public AttributeInfo get_Attribute(eAttributeID id)
        {
            var attributes=CoreManager.Current.CharacterFilter.Attributes;
            return attributes.Values.TryGetValue((CharFilterAttributeType)id,out var data)?new AttributeInfo(data):null;
        }
        internal readonly Dictionary<int,SkillInfo> Skills=new Dictionary<int,SkillInfo>();
        public SkillInfo get_Skill(eSkillID id)
        {
            if(Skills.TryGetValue((int)id,out var info))return info;
            var files=(Decal.Filters.FileService)Decal.Adapter.CoreManager.Current.FileService;
            return new SkillInfo {Name=files.SkillTable.GetById((int)id)?.Name??""};
        }
    }
}
namespace Decal.Adapter.Wrappers
{
    public class HotkeyEventArgs : EventArgs {public string Title {get;internal set;} public bool Eat {get;set;}}
    public class HotkeyWrapper : MarshalByRefObject, IDisposable
    {
        public string Title {get;}
        public string Description {get;}
        public int VirtualKey {get;}
        public bool AltState {get;}
        public bool ControlState {get;}
        public bool ShiftState {get;}
        public HotkeyWrapper(string title,string description):this(title,description,0,false,false,false){}
        public HotkeyWrapper(string title,string description,int key,bool alt,bool control,bool shift)
        {Title=title;Description=description;VirtualKey=key;AltState=alt;ControlState=control;ShiftState=shift;}
        // This wrapper is a snapshot of a binding and owns no COM reference.
        public void Dispose(){}
    }
    public class HotkeySystem : MarshalByRefObject, IDisposable
    {
        readonly Dictionary<Tuple<string,string>,VirindiHotkeySystem.VHotkeyInfo> keys=new Dictionary<Tuple<string,string>,VirindiHotkeySystem.VHotkeyInfo>();
        public event EventHandler<HotkeyEventArgs> Hotkey;
        public bool Exists(string title){return keys.Keys.Any(k=>k.Item2==title);}
        public void Dispose()
        {
            foreach(var key in keys.Values)VirindiHotkeySystem.VHotkeySystem.Instance.RemoveHotkey(key);
            keys.Clear();
            Hotkey=null;
        }
        public HotkeyWrapper GetHotkey(string group,string title)
        {
            if(!keys.TryGetValue(Tuple.Create(group,title),out var key))return null;
            var chord=key.Shortcut;
            return new HotkeyWrapper(title,key.Description,(int)(chord&System.Windows.Forms.Keys.KeyCode),
                key.AltState,key.ControlState,(chord&System.Windows.Forms.Keys.Shift)!=0);
        }
        public void AddHotkey(string group,HotkeyWrapper key)
        {
            if(key==null)throw new ArgumentNullException(nameof(key));
            AddHotkey(group,key.Title,key.Description,key.VirtualKey,key.AltState,key.ControlState,key.ShiftState);
        }
        public void DeleteHotkey(string group,string title)
        {
            var id=Tuple.Create(group,title);
            if(!keys.TryGetValue(id,out var key))return;
            keys.Remove(id);
            VirindiHotkeySystem.VHotkeySystem.Instance.RemoveHotkey(key);
        }
        public void AddHotkey(string group,string title,string description){AddHotkey(group,title,description,0,false,false,false);}
        public void AddHotkey(string group,string title,string description,int key,bool alt,bool control,bool shift)
        {
            var system=VirindiHotkeySystem.VHotkeySystem.Instance;
            DeleteHotkey(group,title);
            var binding=new VirindiHotkeySystem.VHotkeyInfo(group,true,title,description,key,alt,control,shift);
            binding.Fired2+=(sender,fired)=>{
                var args=new HotkeyEventArgs {Title=title};
                Hotkey?.Invoke(this,args);
                fired.Eat=args.Eat;
            };
            keys[Tuple.Create(group,title)]=binding;
            system.AddHotkey(binding);
        }
    }
}
namespace ICSharpCode.SharpZipLib.Zip
{
    public class ZipEntry
    {
        internal ZipArchiveEntry Entry;
        public string Name {get{return Entry.FullName;}}
        public int ZipFileIndex {get;internal set;}
    }
    public class ZipFile : System.Collections.IEnumerable,IDisposable
    {
        private readonly ZipArchive archive;
        private readonly List<ZipEntry> entries;
        public ZipFile(string file)
        {
            archive=new ZipArchive(File.OpenRead(file),ZipArchiveMode.Read);
            entries=archive.Entries.Select((e,i)=>new ZipEntry {Entry=e,ZipFileIndex=i}).ToList();
        }
        public System.Collections.IEnumerator GetEnumerator(){return entries.GetEnumerator();}
        public ZipEntry GetEntry(string name){return entries.FirstOrDefault(e=>e.Name==name);}
        public Stream GetInputStream(int index){return GetInputStream(entries[index]);}
        public Stream GetInputStream(ZipEntry entry){return entry.Entry.Open();}
        public void Close(){archive.Dispose();}
        public void Dispose(){Close();}
    }
}

namespace Decal.Interop.Core
{
    public struct tagRECT {public int left,top,right,bottom;}
}
namespace Decal.Interop.Inject
{
    public enum ePositionType { ePositionByIndex, ePositionByID }
    public interface IControl
    {
        int get_ID();
        int get_ChildCount();
        IControl get_Child(int position,ePositionType type);
        void DestroyChild(int position,ePositionType type);
    }

    // Item Tool uses the Decal layer interface to read and set a control's bounds.
    public interface ILayer
    {
        Decal.Interop.Core.tagRECT get_Position();
        void set_Position(ref Decal.Interop.Core.tagRECT bounds);
    }
}

namespace Legacy
{
    public static class TankCombat
    {
        internal static float Power=-1;
        public static bool AttackPower(float power)
        {
            if(float.IsNaN(power)||power<0||power>1)return false;
            Power=power;return true;
        }
        public static bool AttackHeight(int height){return height>=1&&height<=3;}
        public static bool Attack(int height,float power)
        {
            var hooks=Decal.Adapter.CoreManager.Current.Actions;
            int target=hooks.CurrentSelection;
            if(target==0||!AttackHeight(height)||!Decal.Adapter.CoreManager.Current.CharacterFilter.InWorld)return false;
            if(power==-1)power=Power;
            Power=-1;
            if(float.IsNaN(power)||power>1||(power<0&&power!=-1))return false;
            var player=Decal.Adapter.CoreManager.Current.CharacterFilter.Id;
            DecalHost.Output.WriteLine("ACTION\t"+player+"\tATTACK\t"+target+"\t"+height+"\t"+
                power.ToString("R",System.Globalization.CultureInfo.InvariantCulture));
            return true;
        }
        public static void RequestHealth(int target){Companion.Request("QUERYHEALTH",target);}
        // The original equipment controller requests hand 0 for primary and 1 for offhand.
        public static void WieldMelee(int item,bool wield,int hand)
        {
            if(wield&&(hand==0||hand==1))Companion.Request("WIELDHAND",item,hand);
        }
        public static void Cast(int spell,int target){Companion.Request("CAST",spell,target);}
        public static bool Cancel(){Power=-1;Companion.Request("ENDATTACK",0);return true;}
    }

    public static class PlayerStats
    {
        public static void ReadDoorOpen(int id,ref bool open)
        {
            var obj=Decal.Adapter.CoreManager.Current.WorldFilter[id];
            // The original reader leaves the cached value alone when the physics object is absent.
            if(obj?.PhysicsState is int state)open=(state&4)!=0;
        }

        public static bool Position(int id,out float x,out float y,out float z,out int cell)
        {
            var core=Decal.Adapter.CoreManager.Current;
            if(id!=0&&id==core.CharacterFilter.Id)
            {
                var player=core.Actions;
                cell=player.Landcell;x=(float)player.LocationX;y=(float)player.LocationY;z=(float)player.LocationZ/240f;
                return cell!=0;
            }
            var obj=core.WorldFilter[id];
            cell=obj?.Values((Decal.Adapter.Wrappers.LongValueKey)218103811)??0;
            var p=obj?.RawCoordinates();
            x=(float)(p?.X??0);y=(float)(p?.Y??0);z=(float)(p?.Z??0)/240f;
            return cell!=0&&p!=null;
        }
        public static int SkillValue(int id,bool buffed)
        {
            var skills=Decal.Adapter.CoreManager.Current.CharacterFilter.Underlying.Skills;
            return skills.TryGetValue(id,out var skill)?(buffed?skill.Buffed:skill.Base):0;
        }
    }
}

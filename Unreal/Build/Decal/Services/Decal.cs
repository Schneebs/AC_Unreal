using System;
using System.Collections;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Drawing;
using System.Linq;
using Decal.Adapter.Wrappers;
using Decal.Interop.Filters;

// These are managed contracts. No COM activation or retail process pointers.
namespace Decal.Adapter
{
    public abstract class FilterBase : Extension
    {
        protected NetServiceHost Host {get;}=new NetServiceHost();
        protected event EventHandler<NetworkMessageEventArgs> ServerDispatch,ClientDispatch;
        internal void Dispatch(Message message,bool inbound)
        {
            var callback=inbound?ServerDispatch:ClientDispatch;
            callback?.Fire(this,new NetworkMessageEventArgs {Message=message});
        }
        protected override void Startup() {}
        protected override void Shutdown() {}
    }
    public class DisposableByRefObject : MarshalByRefObject,IDisposable
    {
        bool disposed;
        public event EventHandler Disposing;
        public void Dispose(){Dispose(true);GC.SuppressFinalize(this);}
        protected virtual void Dispose(bool userCalled)
        {
            if(disposed)return;
            disposed=true;
            if(userCalled)
            {
                try{Disposing?.Invoke(this,EventArgs.Empty);}catch(Exception){}
            }
        }
        protected void EnforceDisposedOnce()
        {
            if(disposed)throw new ObjectDisposedException(GetType().ToString());
        }
    }
    public class GenericDisposableWrapper<T> : DisposableByRefObject where T:new()
    {
        public T Underlying {get;}=new T();
    }
    public enum MessageDirection {Inbound,Outbound}
    public class MessageStruct : MarshalByRefObject
    {
        internal Dictionary<string,object> Fields = new Dictionary<string,object>(StringComparer.InvariantCultureIgnoreCase);
        internal MessageStruct[] Rows;
        internal struct Field { internal string Name;internal object Value;internal int Start,Length; }
        internal List<Field> Layout;
        internal int ParentIndex;
        public MessageStruct Parent {get;internal set;}
        public object Next => Parent?[ParentIndex+1];
        public int Count => Rows?.Length ?? Layout?.Count ?? Fields.Count;
        internal ArraySegment<byte> Wire {get;set;}
        public byte[] RawData {get{
            if(Parent?.Layout!=null && Parent.Rows==null && ParentIndex<Parent.Layout.Count)
                return Parent.RawValue(ParentIndex);
            if(Wire.Array==null)return Array.Empty<byte>();
            var bytes=new byte[Wire.Count];
            Buffer.BlockCopy(Wire.Array,Wire.Offset,bytes,0,bytes.Length);
            return bytes;
        }}
        internal int Index(string key)
        {
            if(key==null)return -1;
            if(Rows!=null)return int.TryParse(key,out int i) && i>=0 && i<Rows.Length && i.ToString()==key ? i : -1;
            if(Layout!=null)return Layout.FindIndex(f=>StringComparer.InvariantCultureIgnoreCase.Equals(f.Name,key));
            int index=0;
            foreach(var name in Fields.Keys){if(StringComparer.InvariantCultureIgnoreCase.Equals(name,key))return index;index++;}
            return -1;
        }
        public object this[int i] => i<0||i>=Count ? null : Rows!=null ? Rows[i] : Layout!=null ? Layout[i].Value : Fields.Values.ElementAt(i);
        public object this[string key] {get{
            if(key==null)return null;
            if(Rows!=null)return this[Index(key)];
            return Fields.TryGetValue(key,out var v)?v:null;
        }}
        public string Name(int i) => i<0||i>=Count ? null : Rows!=null ? i.ToString() : Layout!=null ? Layout[i].Name : Fields.Keys.ElementAt(i);
        public string Name(string key) => Name(Index(key));
        public MessageStruct Struct(string key){return this[key] as MessageStruct;}
        public MessageStruct Struct(int index){return this[index] as MessageStruct;}
        static T FieldValue<T>(object value)
        {
            if(value==null)return default(T);
            if(value is T exact)return exact;
            var converter=System.ComponentModel.TypeDescriptor.GetConverter(value.GetType());
            if(converter.CanConvertTo(typeof(T)))return (T)converter.ConvertTo(value,typeof(T));
            return (T)value;
        }
        public T Value<T>(int index){return FieldValue<T>(this[index]);}
        public T Value<T>(string name){return FieldValue<T>(this[name]);}
        public byte[] RawValue(string name) => RawValue(Index(name));
        public byte[] RawValue(int i)
        {
            if(i<0 || i>=Count)return null;
            if(Rows!=null)return Rows[i]?.RawData;
            if(Layout==null || Wire.Array==null)return null;
            var field=Layout[i];
            var bytes=new byte[field.Length];
            Buffer.BlockCopy(Wire.Array,field.Start,bytes,0,bytes.Length);
            return bytes;
        }
    }
    public class Message : MessageStruct
    {
        public int Type {get;internal set;}
        public Message(){}
        internal static NetParser.MemberParser GetParser(int type,MessageDirection direction)=>
            MessageWire.Parser(type,direction==MessageDirection.Inbound);
        internal Message(byte[] bytes,NetParser.MemberParser parser){MessageWire.Decode(this,bytes,parser);}
    }
    public class NetworkMessageEventArgs : EventArgs {public Message Message {get;internal set;}}
    public class MessageProcessedEventArgs : EventArgs
    {
        public Message Message {get;internal set;}
        public int Size => Message.Wire.Count;
        // Retail owns this buffer for the duration of the callback. Keep any
        // unmanaged reader inside this x86 helper and off the game's own memory.
        private System.Runtime.InteropServices.GCHandle pinned;
        private bool active=true;
        public int Data {get{
            if(!active || Size==0)return 0;
            if(!pinned.IsAllocated)pinned=System.Runtime.InteropServices.GCHandle.Alloc(Message.RawData,System.Runtime.InteropServices.GCHandleType.Pinned);
            return pinned.AddrOfPinnedObject().ToInt32();
        }}
        internal void Finish(){active=false;if(pinned.IsAllocated)pinned.Free();}
    }
    public class ChatParserInterceptEventArgs : EatableEventArgs {public string Text {get;internal set;}}
    public class StatusTextInterceptEventArgs : EatableEventArgs {public string Text {get;protected set;} internal StatusTextInterceptEventArgs(string text,bool eaten){Text=text;Eat=eaten;}}
    public class ChatClickInterceptEventArgs : EatableEventArgs {public int Id {get;internal set;} public string Text {get;internal set;}}
    public class WindowMessageEventArgs : EatableEventArgs {public short Msg {get;internal set;} public int WParam {get;internal set;} public int LParam {get;internal set;}}
    public class RegionChange3DEventArgs : EventArgs
    {
        public System.Drawing.Rectangle Rect {get;internal set;}
        public int Left=>Rect.Left;
        public int Top=>Rect.Top;
        public int Right=>Rect.Right;
        public int Bottom=>Rect.Bottom;
    }
    public class ItemDestroyedEventArgs : EventArgs {public int ItemGuid {get;internal set;}}
    public class ContainerOpenedEventArgs : EventArgs {public int ItemGuid {get;internal set;}}
    public class ItemSelectedEventArgs : EventArgs {public int ItemGuid {get;internal set;}}
    public abstract partial class Extension
    {
        protected event EventHandler<ChatParserInterceptEventArgs> CommandLineText {add{Core.CommandLineText+=value;}remove{Core.CommandLineText-=value;}}
        protected event EventHandler<WindowMessageEventArgs> WindowMessage {add{Core.WindowMessage+=value;}remove{Core.WindowMessage-=value;}}
        protected event EventHandler<ChatClickInterceptEventArgs> ChatNameClicked {add{Core.ChatNameClicked+=value;}remove{Core.ChatNameClicked-=value;}}
        protected event EventHandler<MessageProcessedEventArgs> MessageProcessed {add{Core.MessageProcessed+=value;}remove{Core.MessageProcessed-=value;}}
        protected event EventHandler<ItemSelectedEventArgs> ItemSelected {add{Core.ItemSelected+=value;}remove{Core.ItemSelected-=value;}}
        protected event EventHandler<ItemDestroyedEventArgs> ItemDestroyed {add{Core.ItemDestroyed+=value;}remove{Core.ItemDestroyed-=value;}}
        protected event EventHandler<ContainerOpenedEventArgs> ContainerOpened {add{Core.ContainerOpened+=value;}remove{Core.ContainerOpened-=value;}}
        protected event EventHandler<RegionChange3DEventArgs> RegionChange3D {add{Core.RegionChange3D+=value;}remove{Core.RegionChange3D-=value;}}
        internal void Resized(){Core.RegionChanged(new RegionChange3DEventArgs {Rect=DesktopContext.World});}
    }
    public abstract partial class PluginBase
    {
        internal bool Status(string text)=>((Decal.Interop.Core.Site)Host.Underlying).Status(text);
        protected event EventHandler<NetworkMessageEventArgs> ServerDispatch {add{Core.EchoFilter.ServerDispatch+=value;}remove{Core.EchoFilter.ServerDispatch-=value;}}
        protected event EventHandler<NetworkMessageEventArgs> ClientDispatch {add{Core.EchoFilter.ClientDispatch+=value;}remove{Core.EchoFilter.ClientDispatch-=value;}}
        protected event EventHandler GraphicsReset;
        internal void ResetGraphics(){GraphicsReset?.Fire(Host.Render,EventArgs.Empty);}
    }
    public partial class CoreManager
    {
        public WorldFilter WorldFilter {get;}=new WorldFilter();
        public FilterBase FileService {get;}=new Decal.Filters.FileService();
        public Wrappers.EchoFilter2 EchoFilter {get;}=new Wrappers.EchoFilter2();
        public HotkeySystem HotkeySystem {get;}=new HotkeySystem();
        public D3DService D3DService {get;}=new D3DService();
        public event EventHandler<ChatParserInterceptEventArgs> CommandLineText;
        public event EventHandler<StatusTextInterceptEventArgs> StatusBoxMessage;
        internal bool HasStatusListeners=>StatusBoxMessage!=null;
        internal bool Status(string text,bool eaten)=>StatusBoxMessage.Intercept(this,new StatusTextInterceptEventArgs(text,eaten));
        internal bool HasCommandListener=>CommandLineText!=null;
        public event EventHandler<ChatClickInterceptEventArgs> ChatNameClicked;
        public event EventHandler<WindowMessageEventArgs> WindowMessage;
        public event EventHandler<RegionChange3DEventArgs> RegionChange3D;
        internal void RegionChanged(RegionChange3DEventArgs args){RegionChange3D?.Fire(this,args);}
        public event EventHandler<ItemDestroyedEventArgs> ItemDestroyed;
        public event EventHandler<ContainerOpenedEventArgs> ContainerOpened;
        public event EventHandler<ItemSelectedEventArgs> ItemSelected;
        internal void Selection(int id)
        {
            if(Actions.CurrentSelection==id)return;
            Actions.CurrentSelection=id;
            ItemSelected?.Fire(this,new ItemSelectedEventArgs {ItemGuid=id});
        }
        internal void Container(int id)
        {
            if(Actions.GameContainer==id)return;
            Actions.OpenedContainer=id;
            if(id!=0)ContainerOpened?.Fire(this,new ContainerOpenedEventArgs {ItemGuid=id});
        }
        public event EventHandler<MessageProcessedEventArgs> MessageProcessed;
        public event EventHandler<EventArgs> PluginTermComplete;
        internal bool Command(string line)
        {
            var args=new ChatParserInterceptEventArgs {Text=line};
            return CommandLineText.Intercept(this,args);
        }
        internal void Removed(int id){ItemDestroyed?.Fire(this,new ItemDestroyedEventArgs {ItemGuid=id});}
        internal bool HasClickListeners=>ChatNameClicked!=null;
        internal bool Click(string text,int id)=>ChatNameClicked.Intercept(this,new ChatClickInterceptEventArgs {Text=text,Id=id});
        internal bool DispatchKey(short message,int key,int detail)
        {
            var args=new WindowMessageEventArgs {Msg=message,WParam=key,LParam=detail};
            return WindowMessage.Intercept(this,args);
        }
        internal void Mouse(short msg,int flags,int x,int y)
        {
            WindowMessage?.Fire(this,new WindowMessageEventArgs {Msg=msg,WParam=flags,LParam=(x&65535)|(y<<16)});
        }
        internal void Process(Message msg)
        {
            if(MessageProcessed==null)return;
            if(msg.Wire.Array==null)MessageWire.EncodeSnapshot(msg);
            var args=new MessageProcessedEventArgs {Message=msg};
            try{MessageProcessed.Fire(this,args);}finally{args.Finish();}
        }
    }
}
namespace Decal.Adapter.Wrappers
{
    public enum CharFilterIndex {Vassals,Enchantments,Vitals,Attributes,Skills,Characters,Spells}
    public enum CharFilterSkillType {Axe=1,Bow=2,Crossbow=3,Dagger=4,Mace=5,MeleeDefense=6,MissileDefense=7,Spear=9,Staff=10,Sword=11,ThrownWeapons=12,Unarmed=13,ArcaneLore=14,MagicDefense=15,ManaConversion=16,ItemTinkering=18,AssessPerson=19,Deception=20,Healing=21,Jump=22,Lockpick=23,Run=24,AssessCreature=27,WeaponTinkering=28,ArmorTinkering=29,MagicItemTinkering=30,CreatureEnchantment=31,ItemEnchantment=32,LifeMagic=33,WarMagic=34,Leadership=35,Loyalty=36,Fletching=37,Alchemy=38,Cooking=39,Salvaging=40,TwoHandedCombat=41,Gearcraft=42,VoidMagic=43,HeavyWeapons=44,LightWeapons=45,FinesseWeapons=46,MissileWeapons=47,Shield=48,DualWield=49,Recklessness=50,SneakAttack=51,DirtyFighting=52,Summoning=54}
    public enum CharFilterAttributeType {Strength=1,Endurance,Quickness,Coordination,Focus,Self}
    public enum CharFilterVitalType {Health=2,Stamina=4,Mana=6}
    public enum VitalType {MaximumHealth=1,CurrentHealth,MaximumStamina,CurrentStamina,MaximumMana,CurrentMana,BaseHealth,BaseStamina,BaseMana}
    public enum AttributeType
    {
        CurrentStrength=1,CurrentEndurance,CurrentQuickness,CurrentCoordination,CurrentFocus,CurrentSelf,
        BaseStrength,BaseEndurance,BaseQuickness,BaseCoordination,BaseFocus,BaseSelf
    }
    public enum SkillType
    {
        CurrentMeleeDefense=6,CurrentMissileDefense,CurrentArcaneLore=14,CurrentMagicDefense,CurrentManaConversion,
        CurrentItemTinkering=18,CurrentAssessPerson,CurrentDeception,CurrentHealing,CurrentJump,CurrentLockpick,CurrentRun,
        CurrentAssessCreature=27,CurrentWeaponTinkering,CurrentArmorTinkering,CurrentMagicItemTinkering,CurrentCreatureEnchantment,
        CurrentItemEnchantment,CurrentLifeMagic,CurrentWarMagic,CurrentLeadership,CurrentLoyalty,CurrentFletchingSkill,
        CurrentAlchemySkill,CurrentCookingSkill,CurrentSkillSalvaging,CurrentTwoHandedCombat,CurrentGearcraft,CurrentVoidMagic,
        CurrentHeavyWeapons,CurrentLightWeapons,CurrentFinesseWeapons,CurrentMissileWeapons,CurrentShield,CurrentDualWield,
        CurrentRecklessness,CurrentSneakAttack,CurrentDirtyFighting,CurrentSummoning=54,
        BaseMeleeDefense=56,BaseMissileDefense,BaseArcaneLore=64,BaseMagicDefense,BaseManaConversion,
        BaseItemTinkering=68,BaseAssessPerson,BaseDeception,BaseHealing,BaseJump,BaseLockpick,BaseRun,
        BaseAssessCreature=77,BaseWeaponTinkering,BaseArmorTinkering,BaseMagicItemTinkering,BaseCreatureEnchantment,
        BaseItemEnchantment,BaseLifeMagic,BaseWarMagic,BaseLeadership,BaseLoyalty,BaseFletchingSkill,
        BaseAlchemySkill,BaseCookingSkill,BaseSkillSalvaging,BaseTwoHandedCombat,BaseGearcraft,BaseVoidMagic,
        BaseHeavyWeapons,BaseLightWeapons,BaseFinesseWeapons,BaseMissileWeapons,BaseShield,BaseDualWield,
        BaseRecklessness,BaseSneakAttack,BaseDirtyFighting,BaseSummoning=104
    }
    public enum CombatState {Peace=1,Melee=2,Missile=4,Magic=8}
    public enum TrainingType {Unusable,Untrained,Trained,Specialized}
    public enum PortalEventType {EnterPortal,ExitPortal}
    public enum LogoffEventType {Requested,Authorized}
    public enum FellowshipEventType {Create,Quit,Dismiss,Recruit,Disband}
    public class ChangePortalModeEventArgs : EventArgs {public PortalEventType Type {get;internal set;}}
    public class ChangeFellowshipEventArgs : EventArgs {public int Id {get;internal set;} public FellowshipEventType Type {get;internal set;}}
    public enum CastEventType {Untargetted,Targetted}
    public class SpellCastEventArgs : EventArgs
    {
        public int SpellId {get;internal set;}
        public int TargetId {get;internal set;}
        public CastEventType EventType {get;set;}
    }
    public class ChangeVitalEventArgs : EventArgs {public CharFilterVitalType Type {get;internal set;} public int Amount {get;internal set;}}
    public class StatusMessageEventArgs : EventArgs
    {
        internal StatusMessageEventArgs(int type,string text){Type=type;Text=text;}
        public int Type {get;}
        public string Text {get;}
    }
    public class SettingsEventArgs : EventArgs {public int Setting {get;internal set;}}
    public class ChangeSettingsFlagsEventArgs : EventArgs {public int Settings {get;internal set;}}
    public class ChangeOptionEventArgs : EventArgs {public int Option {get;internal set;} public int Value {get;internal set;}}
    public class SpellbookEventArgs : EventArgs {public AddRemoveEventType Type {get;internal set;} public int Spell {get;internal set;}}
    public class ChangeSpellbarEventArgs : EventArgs
    {
        public AddRemoveEventType Type {get;internal set;}
        public int Tab {get;internal set;}
        public int Slot {get;internal set;}
        public int SpellId {get;internal set;}
    }
    public enum PlayerXPEventType {Total,Unassigned}
    public enum PlayerModifyEventType {Skill,Attribute,Vital,Statistic,Allegiance,Augmentation}
    public class ChangeExperienceEventArgs : EventArgs
    {
        public PlayerXPEventType Type {get;internal set;}
        public int Amount {get;internal set;}
    }
    public class ChangePlayerEventArgs : EventArgs
    {
        public PlayerModifyEventType Type {get;internal set;}
        public int Stat {get;internal set;}
    }
    public class ChangeShortcutEventArgs : EventArgs
    {
        public AddRemoveEventType Type {get;internal set;}
        public int Slot {get;internal set;}
        public int ObjectId {get;internal set;}
    }
    public class DeathEventArgs : EventArgs {public string Text {get;internal set;}}
    public partial class SkillInfoWrapper
    {
        public int Buffed {get;internal set;}
        public TrainingType Training {get;internal set;}
    }
    public enum AddRemoveEventType {Add,Delete}
    public class ChangeEnchantmentsEventArgs : EventArgs
    {
        public AddRemoveEventType Type {get;internal set;}
        public EnchantmentWrapper Enchantment {get;internal set;}
    }
    public class EnchantmentWrapper
    {
        public int SpellId {get;internal set;}
        public int Layer {get;internal set;}
        public int Family {get;internal set;}
        public int Affected {get;internal set;}
        public int AffectedMask {get;internal set;}
        public double Adjustment {get;internal set;}
        public double Duration {get;internal set;}
        internal double RemainingAtReceipt;
        readonly System.Diagnostics.Stopwatch elapsed=System.Diagnostics.Stopwatch.StartNew();
        public int TimeRemaining {get{return Duration<0?-1:(int)Math.Min(int.MaxValue,Math.Max(0,RemainingAtReceipt-elapsed.Elapsed.TotalSeconds));}}
        public DateTime Expires {get{return DateTime.Now.AddSeconds(TimeRemaining);}}
    }
    public class IndexedCollection<T,K,V> : IEnumerable<V> where V:new()
    {
        internal readonly Dictionary<K,V> Values=new Dictionary<K,V>();
        public int Count {get{return Values.Count;}}
        public V this[K key] {get{V v;return Values.TryGetValue(key,out v)?v:new V();}}
        public IEnumerator<V> GetEnumerator(){return Values.Values.GetEnumerator();}
        IEnumerator IEnumerable.GetEnumerator(){return GetEnumerator();}
    }
    public class HookIndexer<T>
    {
        internal readonly Dictionary<int,int> Values=new Dictionary<int,int>();
        public int this[T key] {get{int v;Values.TryGetValue(Convert.ToInt32(key),out v);return v;}}
    }
    public partial class CharacterFilter
    {
        public int Age {get;internal set;}
        public int Level {get;internal set;}
        long? totalXP,unassignedXP;
        public long TotalXP {get=>totalXP??0;internal set=>SetExperience(ref totalXP,value,PlayerXPEventType.Total);}
        public long UnassignedXP {get=>unassignedXP??0;internal set=>SetExperience(ref unassignedXP,value,PlayerXPEventType.Unassigned);}
        void SetExperience(ref long? stored,long value,PlayerXPEventType type)
        {
            var previous=stored;
            stored=value;
            if(previous.HasValue && previous!=value && InWorld)
                ChangeExperience?.Fire(this,new ChangeExperienceEventArgs {Type=type,Amount=unchecked((int)(value-previous.Value))});
        }
        public event EventHandler<ChangeExperienceEventArgs> ChangeExperience;
        public event EventHandler<ChangeShortcutEventArgs> ChangeShortcut;
        public event EventHandler<ChangePlayerEventArgs> ChangePlayer;
        public event EventHandler ActionComplete;
        public event EventHandler<StatusMessageEventArgs> StatusMessage;
        internal void NotifyStatus(int type,string text){StatusMessage?.Fire(this,new StatusMessageEventArgs(type,text));}
        internal void Used(){ActionComplete?.Fire(this,EventArgs.Empty);}
        internal void Modified(PlayerModifyEventType type,int stat)
        {
            if(InWorld)ChangePlayer?.Fire(this,new ChangePlayerEventArgs {Type=type,Stat=stat});
        }
        int[] shortcuts;
        public int Shortcut(int slot)=>shortcuts!=null && slot>=0 && slot<shortcuts.Length?shortcuts[slot]:0;
        internal void ReadShortcuts(int[] next)
        {
            var previous=shortcuts;
            shortcuts=next;
            if(previous==null || !InWorld)return;
            for(int slot=0;slot<Math.Max(previous.Length,next.Length);++slot)
            {
                int before=slot<previous.Length?previous[slot]:0,after=Shortcut(slot);
                if(before==after)continue;
                if(before!=0)ChangeShortcut?.Fire(this,new ChangeShortcutEventArgs {Slot=slot,ObjectId=before,Type=AddRemoveEventType.Delete});
                if(after!=0)ChangeShortcut?.Fire(this,new ChangeShortcutEventArgs {Slot=slot,ObjectId=after,Type=AddRemoveEventType.Add});
            }
        }
        public bool IsSpellKnown(int spell)=>Known.Contains(spell);
        public string ClassTemplate {get;internal set;}="";
        public int LoginStatus=>InWorld?3:Id!=0?2:0;
        public long XPToNextLevel {get;internal set;}
        internal long? Luminance;
        public int Rank {get;internal set;}
        public int CharacterOptionFlags {get;internal set;}
        // A locally scoped profile label, never the login account or password.
        public string AccountName {get;internal set;}="ACUnreal";
        public IndexedCollection<CharFilterIndex,CharFilterSkillType,SkillInfoWrapper> Skills {get;}=new IndexedCollection<CharFilterIndex,CharFilterSkillType,SkillInfoWrapper>();
        public IndexedCollection<CharFilterIndex,int,EnchantmentWrapper> Enchantments {get;}=new IndexedCollection<CharFilterIndex,int,EnchantmentWrapper>();
        internal readonly List<int> Known=new List<int>();
        public ReadOnlyCollection<int> SpellBook {get{return Known.AsReadOnly();}}
        public event EventHandler<SpellbookEventArgs> SpellbookChange;
        internal void SpellChanged(int spell,bool add)
        {
            SpellbookChange?.Fire(this,new SpellbookEventArgs {Spell=spell,Type=add?AddRemoveEventType.Add:AddRemoveEventType.Delete});
        }
        public event EventHandler<ChangePortalModeEventArgs> ChangePortalMode;
        public event EventHandler<SpellCastEventArgs> SpellCast;
        public event EventHandler<ChangeVitalEventArgs> ChangeVital;
        public event EventHandler<DeathEventArgs> Death;
        public event EventHandler<ChangeFellowshipEventArgs> ChangeFellowship;
        internal void Portal(bool entering){ChangePortalMode?.Fire(this,new ChangePortalModeEventArgs {Type=entering?PortalEventType.EnterPortal:PortalEventType.ExitPortal});}
        public event EventHandler<ChangeEnchantmentsEventArgs> ChangeEnchantments;
        internal void AuraChanged(EnchantmentWrapper effect,AddRemoveEventType change)
        {
            ChangeEnchantments?.Fire(this,new ChangeEnchantmentsEventArgs {Enchantment=effect,Type=change});
        }
        internal void Cast(int spell,int target){SpellCast?.Fire(this,new SpellCastEventArgs {SpellId=spell,TargetId=target,EventType=target==0?CastEventType.Untargetted:CastEventType.Targetted});}
        internal void Changed(int index,int amount){ChangeVital?.Fire(this,new ChangeVitalEventArgs {Type=(CharFilterVitalType)index,Amount=amount});}
        internal void Died(string text){Death?.Fire(this,new DeathEventArgs {Text=text});}
        internal void Fellow(int id,int type){ChangeFellowship?.Fire(this,new ChangeFellowshipEventArgs {Id=id,Type=(FellowshipEventType)type});}
    }
    public class EchoFilter2 : global::Decal.Interop.Filters.EchoFilter2
    {
        public event EventHandler<NetworkMessageEventArgs> ServerDispatch,ClientDispatch;
        public event IEchoSink2_EchoServerEventHandler EchoServer;
        public event IEchoSink2_EchoClientEventHandler EchoClient;
        internal void Dispatch(Message message,bool inbound)
        {
            CoreManager.Current.ActiveFilter?.Dispatch(message,inbound);
            var callback=inbound?ServerDispatch:ClientDispatch;
            callback?.Fire(this,new NetworkMessageEventArgs {Message=message});
            Delegate sinks=inbound?(Delegate)EchoServer:EchoClient;
            if(sinks==null)return;
            var packet=new global::Decal.Interop.Net.Envelope(message);
            foreach(var sink in RetailEvent.List(sinks))
            {
                try
                {
                    if(inbound)((IEchoSink2_EchoServerEventHandler)sink)(packet);
                    else ((IEchoSink2_EchoClientEventHandler)sink)(packet);
                }
                catch(Exception error){RetailEvent.Report(error);}
            }
        }
    }
    public class DecalWrapper
    {
        public object GetObject(string service)=>GetObject(service,new Guid("00020400-0000-0000-C000-000000000046"));
        public IntPtr Hwnd {get{return Companion.WindowHandle;}}
        public object GetObject(string service,string id)=>GetObject(service,new Guid(id));
        public object GetObject(string service,Guid id)
        {
            if(String.Equals(service,@"services\DecalRender.RenderService",StringComparison.OrdinalIgnoreCase))
                return global::Decal.Interop.Render.RenderService.Instance;
            if(String.Equals(service,@"services\DecalNet.NetService\DecalFilters.EchoFilter2",StringComparison.OrdinalIgnoreCase))
                return CoreManager.Current.EchoFilter;
            if(String.Equals(service,@"services\DecalNet.NetService",StringComparison.OrdinalIgnoreCase) &&
                id==new Guid("AA405035-E001-4CC3-B43A-156206843D64"))return this;
            return CoreManager.Current.Lookup(service);
        }
    }
    public class NetServiceHost
    {
        public HooksWrapper Actions=>CoreManager.Current.Actions;
        public DecalWrapper Decal {get{return CoreManager.Current.Decal;}}
    }
    public partial class PluginHost
    {
        public PluginHost() { Companion.Frame=((global::Decal.Interop.Core.Site)Underlying).Frame; }
        public DecalWrapper Decal {get;}=new DecalWrapper();
        public RenderServiceWrapper Render {get;}=new RenderServiceWrapper();
        public global::Decal.Interop.Core.IPluginSite2 Underlying {get;}=new global::Decal.Interop.Core.Site();
        public int GetKeyboardMapping(string name){return DesktopContext.Key(name);}
    }
    public partial class HooksWrapper
    {
        public global::Decal.Interop.Core.IACHooks Underlying {get;}=new global::Decal.Interop.Core.Site();
        internal void Reset()
        {
            CurrentSelection=Landcell=OpenedContainer=VendorId=BusyState=BusyStateId=0;
            ChatState=false;
            vendorBuy.Clear();vendorSell.Clear();
            LocationX=LocationY=LocationZ=Heading=0;
            Vital.Values.Clear();Attribute.Values.Clear();Skill.Values.Clear();SkillTrainLevel.Values.Clear();SkillTotalXP.Values.Clear();
            AttributeClicks.Values.Clear();VitalClicks.Values.Clear();SkillClicks.Values.Clear();
        }
        public HookIndexer<VitalType> Vital {get;}=new HookIndexer<VitalType>();
        public HookIndexer<AttributeType> Attribute {get;}=new HookIndexer<AttributeType>();
        public HookIndexer<SkillType> Skill {get;}=new HookIndexer<SkillType>();
        public HookIndexer<SkillType> SkillTrainLevel {get;}=new HookIndexer<SkillType>();
        public HookIndexer<SkillType> SkillTotalXP {get;}=new HookIndexer<SkillType>();
        public HookIndexer<AttributeType> AttributeClicks {get;}=new HookIndexer<AttributeType>();
        public HookIndexer<VitalType> VitalClicks {get;}=new HookIndexer<VitalType>();
        public HookIndexer<SkillType> SkillClicks {get;}=new HookIndexer<SkillType>();
        public int CurrentSelection {get;internal set;}
        public int BusyState {get;internal set;}
        public int BusyStateId {get;internal set;}
        // Mag-Tools looks up goods via GetByContainer(OpenedContainer).
        // Preserve the game container underneath so closing a vendor restores it.
        internal int GameContainer;
        public int OpenedContainer {get{return VendorId!=0?VendorId:GameContainer;}internal set{GameContainer=value;}}
        int vendorId;
        public int VendorId {get{return vendorId;}internal set{if(value!=vendorId){vendorBuy.Clear();vendorSell.Clear();vendorId=value;}}}
        readonly Dictionary<int,int> vendorBuy=new Dictionary<int,int>(),vendorSell=new Dictionary<int,int>();
        public void VendorClearBuyList(){vendorBuy.Clear();}
        public void VendorClearSellList(){vendorSell.Clear();}
        public void VendorAddSellList(int id){if(VendorId!=0&&id!=0&&vendorSell.Count<128)vendorSell[id]=Math.Max(1,CoreManager.Current.WorldFilter[id]?.Values(LongValueKey.StackCount)??1);}
        public void VendorAddBuyList(int id,int amount)
        {
            if(VendorId==0||id==0||amount<1||vendorBuy.Count>=128)return;
            int prior;vendorBuy.TryGetValue(id,out prior);
            vendorBuy[id]=(int)Math.Min(int.MaxValue,(long)amount+prior);
        }
        public void VendorBuyAll(){SubmitVendor("BUY",vendorBuy);}
        public void VendorSellAll(){SubmitVendor("SELL",vendorSell);}
        void SubmitVendor(string action,Dictionary<int,int> list)
        {
            if(VendorId==0||list.Count==0)return;
            if(!CoreManager.Current.CharacterFilter.InWorld){list.Clear();return;}
            var rows=string.Join(",",list.Select(p=>p.Key+":"+p.Value));
            DecalHost.Output.WriteLine("ACTION\t"+CoreManager.Current.CharacterFilter.Id+"\t"+action+"\t"+VendorId+"\t0\t"+rows);
            list.Clear();
        }
        public bool ChatState {get;internal set;}
        public int Landcell {get;internal set;}
        public double LocationX {get;internal set;}
        public double LocationY {get;internal set;}
        public double LocationZ {get;internal set;}
        public double Heading {get;internal set;}
        public double HeadingRadians {get{return Heading*Math.PI/180;}}
        public Rectangle RegionWindow {get{return DesktopContext.Window;}}
        public Rectangle Region3D {get{return DesktopContext.World;}}
        public int SelectedStackCount {get;set;}
        public int MaxSelectedStackCount {get{return CoreManager.Current.WorldFilter[CurrentSelection]?.Values((LongValueKey)218103814,1)??0;}}
        public CombatState CombatMode {get;internal set;}=CombatState.Peace;
        public bool IsValidObject(int id){return CoreManager.Current.WorldFilter[id]!=null;}
        public void SelectItem(int id)
        {
            var core=CoreManager.Current;
            if(!core.CharacterFilter.InWorld)return;
            Companion.Request("SELECT",id);
            if(id==0||id==core.CharacterFilter.Id||IsValidObject(id))core.Selection(id);
        }
        [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
        public void RequestId(int id){CoreManager.Current.IDQueue.AddForCaller(id,System.Reflection.Assembly.GetCallingAssembly(),DateTime.MaxValue);}
        public void UseItem(int id,int state){UseItem(id,state,0);}
        public void UseItem(int id,int state,int method)
        {
            // Preserve the container this caller saw open. Two queued close
            // requests must not become an open when the first one succeeds.
            if(state==0)Companion.Request("USE",id,id==GameContainer?GameContainer:0);
            else Companion.Request("ACTIVATE",id,method!=0?method:CurrentSelection);
        }
        public void ApplyItem(int item,int target){Companion.Request("APPLY",item,target);}
        public void CastSpell(int spell,int target){Companion.Request("CAST",spell,target);}
        public void SetCombatMode(CombatState mode){Companion.Request("MODE",(int)mode);}
        public void InvokeChatParser(string line)
        {
            var core=CoreManager.Current;
            if(string.IsNullOrWhiteSpace(line)||line.Length>1024||line.Any(char.IsControl))return;
            string command=line.Trim();
            if(core.Command(command))return;
            var pluginName=VirindiViewService.Service.Plugin?.GetName().Name;
            bool tank=pluginName=="uTank2";
            bool reporterChat=pluginName=="VirindiReporter" &&
                (command.StartsWith("/a ",StringComparison.OrdinalIgnoreCase)||command.StartsWith("/f ",StringComparison.OrdinalIgnoreCase));
            if((tank||pluginName=="MagTools"||pluginName=="ChaosHelper"||reporterChat)&&core.CharacterFilter.InWorld&&
                (command.StartsWith("/")||command.StartsWith("@")))
            {
                string[] words=command.Substring(1).Split(new[]{' '},3,StringSplitOptions.RemoveEmptyEntries);
                if(words.Length==0)return;
                if(tank&&words[0].Equals("og",StringComparison.OrdinalIgnoreCase) && words.Length==3 &&
                    words[1].Equals("summon",StringComparison.OrdinalIgnoreCase))
                {
                    string value=words[2].ToLowerInvariant();
                    if(value=="off"||value=="false"||value=="on"||value=="true")
                    {
                        core.Command("/vt opt set SummonPets "+(value=="on"||value=="true"?"true":"false"));
                        return;
                    }
                }
                if(tank&&!Legacy.MagClient.ToolsOnline&&words[0].Equals("mt",StringComparison.OrdinalIgnoreCase))
                {
                    if(words.Length!=3||!TankToolCommand(words[1].ToLowerInvariant(),words[2].Trim()))
                        DecalHost.Display("Unrecognized Mag-Tools command: "+command);
                    return;
                }
                // Known vTank commands have already gone through its original handler.
                if(tank&&(words[0].Equals("vt",StringComparison.OrdinalIgnoreCase)||words[0].Equals("og",StringComparison.OrdinalIgnoreCase)))
                {
                    DecalHost.Display("Unhandled plugin command: "+command);
                    return;
                }
                string payload=Convert.ToBase64String(System.Text.Encoding.UTF8.GetBytes(command));
                DecalHost.Output.WriteLine("ACTION\t"+core.CharacterFilter.Id+"\tCHATCOMMAND\t0\t0\t"+payload);
                return;
            }
            Companion.Unsupported("outgoing chat");
        }
        bool TankToolCommand(string verb,string argument)
        {
            var core=CoreManager.Current;
            var world=core.WorldFilter;
            int player=core.CharacterFilter.Id;
            if(verb=="face"&&int.TryParse(argument,out var heading))return FaceHeading(heading,true);
            var inventory=world.GetInventory();
            var landscape=world.GetLandscape().Where(o=>o.Id!=player&&o.Values(LongValueKey.Wielder)==0&&o.Point!=null)
                .OrderBy(o=>world.Distance(player,o.Id)).ThenBy(o=>o.Id);
            if(verb=="use"||verb=="usep")
            {
                // Mag-Tools checks exact matches in inventory and landscape before partial names.
                var items=inventory.Concat(landscape);
                var item=items.FirstOrDefault(o=>string.Equals(o.Name,argument,StringComparison.OrdinalIgnoreCase));
                if(item==null&&verb=="usep")item=items.FirstOrDefault(o=>o.Name.IndexOf(argument,StringComparison.OrdinalIgnoreCase)>=0);
                if(item!=null)UseItem(item.Id,0);
                return true;
            }
            int split=argument.LastIndexOf(" to ",StringComparison.OrdinalIgnoreCase);
            if(verb!="give"||split<=0||split+4>=argument.Length)return false;
            string name=argument.Substring(0,split).Trim(),recipient=argument.Substring(split+4).Trim();
            var gift=inventory.FirstOrDefault(o=>string.Equals(o.Name,name,StringComparison.OrdinalIgnoreCase));
            var target=landscape.FirstOrDefault(o=>string.Equals(o.Name,recipient,StringComparison.OrdinalIgnoreCase));
            if(gift!=null&&target!=null)GiveItem(gift.Id,target.Id);
            return true;
        }
        public void MoveItem(int id,int pack,int slot,bool stack)
        {
            if(!CoreManager.Current.CharacterFilter.InWorld)return;
            var player=CoreManager.Current.CharacterFilter.Id;
            if(player!=0)DecalHost.Output.WriteLine("ACTION\t"+player+"\tPACK\t"+id+"\t"+pack+"\t"+slot+"\t"+(stack?"1":"0"));
        }
        public void MoveItem(int id,int destination){Companion.Request("MOVE",id,destination);}
        public void GiveItem(int id,int target){Companion.Request("GIVE",id,target);}
        public void SalvagePanelAdd(int id){Companion.Request("SALVAGEADD",id);}
        public void SalvagePanelSalvage(){Companion.Request("SALVAGE",0);}
        public void SetAutorun(bool run){Companion.MovementBit(2,run);}
        public bool FaceHeading(double heading,bool option)
        {
            if(double.IsNaN(heading)||double.IsInfinity(heading)||!CoreManager.Current.CharacterFilter.InWorld)return false;
            Companion.Request("FACE",(int)Math.Round((heading%360)*1000));return true;
        }
        public void SetIdleTime(double duration){} // No retail idle timer to reset.
        public IntPtr PhysicsObject(int id){return IntPtr.Zero;}
        public IntPtr WeenieObject(int id){return IntPtr.Zero;}
    }
}

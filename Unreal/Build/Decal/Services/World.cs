using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq;
using Decal.Adapter;

namespace Decal.Adapter.Wrappers
{
    public enum WorldChangeType {SizeChange,StorageChange,IdentReceived,VendorIdentReceived,ManaChange}
    public enum ObjectClass
    {
        Unknown, MeleeWeapon, Armor, Clothing, Jewelry, Monster, Food, Money, Misc, MissileWeapon, Container,
        Gem, SpellComponent, Key, Portal, TradeNote, ManaStone, Plant, BaseCooking, BaseAlchemy, BaseFletching,
        CraftedCooking, CraftedAlchemy, CraftedFletching, Player, Vendor, Door, Corpse, Lifestone, HealingKit,
        Lockpick, WandStaffOrb, Bundle, Book, Journal, Sign, Housing, Npc, Foci, Salvage, Ust, Services,
        Scroll, NumObjectClasses
    }
    public enum LongValueKey {EquippedSlots=10,CurrentMana=107,MaximumMana=108,Type=218103808,Icon,Container,StackCount=218103814,StackMax,SlotLegacy=218103817,Wielder,WieldingSlot,IconOutline=218103824,MissileType,UsageMask,CreateFlags1=218103832,CreateFlags2,Category,Behavior,SpellCount=218103838,Unknown10=218103843,PhysicsDataFlags=218103847,ActiveSpellCount,Slot=231735296}
    public enum DoubleValueKey {ApproachDistance=167772168,SalvageWorkmanship}
    public enum BoolValueKey {}
    public enum StringValueKey {Name=1,SecondaryName=184549376}
    public class CoordsObject
    {
        public double NorthSouth {get;}
        public double EastWest {get;}
        public CoordsObject(double ns,double ew){NorthSouth=ns;EastWest=ew;}
        public double DistanceToCoords(CoordsObject destination)
        {
            if(destination is null)throw new ArgumentNullException(nameof(destination));
            double ns=NorthSouth-destination.NorthSouth,ew=EastWest-destination.EastWest;
            return Math.Sqrt(ns*ns+ew*ew);
        }
        public double AngleToCoordsRadians(CoordsObject destination)
        {
            if(destination is null)throw new ArgumentNullException(nameof(destination));
            double bearing=Math.Atan2(destination.EastWest-EastWest,destination.NorthSouth-NorthSouth);
            return bearing<0?bearing+2*Math.PI:bearing;
        }
        public double AngleToCoords(CoordsObject destination){return (180.0/Math.PI)*AngleToCoordsRadians(destination);}
        public override string ToString(){return ToString("0.0");}
        public string ToString(string numberFormat)
        {
            return Math.Abs(NorthSouth).ToString(numberFormat)+(NorthSouth>=0?"N":"S")+", "+
                Math.Abs(EastWest).ToString(numberFormat)+(EastWest>=0?"E":"W");
        }
        public static bool operator ==(CoordsObject a,CoordsObject b){return a is null?b is null:a.Equals(b);}
        public static bool operator !=(CoordsObject a,CoordsObject b){return !(a==b);}
        public bool Equals(CoordsObject other){return !(other is null)&&NorthSouth==other.NorthSouth&&EastWest==other.EastWest;}
        public override bool Equals(object obj){return Equals(obj as CoordsObject);}
        public override int GetHashCode(){return NorthSouth.GetHashCode()^EastWest.GetHashCode();}
    }
    public class Vector3Object
    {
        public Vector3Object(){}
        public Vector3Object(double x,double y,double z){X=x;Y=y;Z=z;}
        public double X {get;internal set;}
        public double Y {get;internal set;}
        public double Z {get;internal set;}
        public static bool operator ==(Vector3Object a,Vector3Object b){return a is null?b is null:a.Equals(b);}
        public static bool operator !=(Vector3Object a,Vector3Object b){return !(a==b);}
        public bool Equals(Vector3Object other){return !(other is null)&&X==other.X&&Y==other.Y&&Z==other.Z;}
        public override bool Equals(object obj){return Equals(obj as Vector3Object);}
        public override string ToString(){return "{X = "+X+", Y = "+Y+", Z = "+Z+"}";}
        public override int GetHashCode(){return X.GetHashCode()^Y.GetHashCode()^Z.GetHashCode();}
    }
    public class Vector4Object
    {
        public Vector4Object(double w,double x,double y,double z){W=w;X=x;Y=y;Z=z;}
        public double W {get;}
        public double X {get;}
        public double Y {get;}
        public double Z {get;}
        public override bool Equals(object obj)=>obj is Vector4Object q && W==q.W && X==q.X && Y==q.Y && Z==q.Z;
        public override int GetHashCode()=>W.GetHashCode()^X.GetHashCode()^Y.GetHashCode()^Z.GetHashCode();
        public override string ToString()=>"{W = "+W+", X = "+X+", Y = "+Y+", Z = "+Z+"}";
    }
    public class WorldObject : DisposableByRefObject
    {
        public int Id {get;internal set;}
        public string Name {get;internal set;}
        public int Container {get;internal set;}
        internal int ContainerType {get{return (Behavior&0x00800000)!=0?2:(Values((LongValueKey)218103834)&512)!=0?1:0;}}
        internal bool SamePlacement(WorldObject other)
        {
            return other.Container==Container && other.Values(LongValueKey.Wielder)==Values(LongValueKey.Wielder) &&
                other.Values((LongValueKey)218103819)==Values((LongValueKey)218103819) &&
                other.Values((LongValueKey)218103817)==Values((LongValueKey)218103817);
        }
        public int Icon {get;internal set;}
        public ObjectClass ObjectClass {get;internal set;}
        public bool HasIdData {get;internal set;}
        public int Type {get{return Values(LongValueKey.Type);}}
        public int Category {get{return Values((LongValueKey)218103834);}}
        public int Behavior {get;internal set;}
        public int GameDataFlags1 {get;internal set;}
        public int PhysicsDataFlags {get;internal set;}
        internal int? PhysicsState;
        internal float Height;
        internal bool RemovedMana,RemovedMaxMana;
        public int LastIdTime {get;internal set;}
        internal CoordsObject Point;
        internal Vector3Object Raw;
        internal Vector4Object Rotation;
        internal readonly Dictionary<int,int> Data=new Dictionary<int,int>();
        internal Dictionary<int,int> AppraisedInts;
        internal double? UseRadius,Workmanship;
        internal double CooldownDuration;
        internal int PetOwner;
        internal string PluralName;
        internal void ApplyPlacement()
        {
            // OBJECT always includes SlotLegacy, even when the pack index is zero.
            if(!Data.TryGetValue((int)LongValueKey.SlotLegacy,out var index))return;
            AppraisedInts?.Remove((int)LongValueKey.EquippedSlots);
            bool worn=Values(LongValueKey.Wielder)!=0;
            if(worn && Exists(LongValueKey.WieldingSlot,out var slots))Data[(int)LongValueKey.EquippedSlots]=slots;
            else Data.Remove((int)LongValueKey.EquippedSlots);
            if(!worn && Container!=0)Data[(int)LongValueKey.Slot]=index;
            else Data.Remove((int)LongValueKey.Slot);
        }
        internal readonly Dictionary<int,double> Doubles=new Dictionary<int,double>();
        internal readonly Dictionary<int,bool> Bools=new Dictionary<int,bool>();
        public List<int> BoolKeys {get{return Bools.Keys.ToList();}}
        public List<int> DoubleKeys {get{
            var keys=Doubles.Keys.ToList();
            if(UseRadius.HasValue)keys.Add((int)DoubleValueKey.ApproachDistance);
            if(Workmanship.HasValue)keys.Add((int)DoubleValueKey.SalvageWorkmanship);
            return keys;}}
        public List<int> LongKeys {get{return AppraisedInts==null?Data.Keys.ToList():Data.Keys.Union(AppraisedInts.Keys).ToList();}}
        public List<int> StringKeys {get{return Strings.Keys.Union(PluralName==null?new[]{1}:new[]{1,(int)StringValueKey.SecondaryName}).ToList();}}
        public bool Values(BoolValueKey key,bool fallback){return Bools.TryGetValue((int)key,out var result)?result:fallback;}
        internal MessageStruct Model=new MessageStruct {Fields={["eleven"]=(byte)0x11}};
        internal readonly Dictionary<int,string> Strings=new Dictionary<int,string>();
        internal readonly List<int> Spells=new List<int>();
        internal readonly List<int> ActiveSpells=new List<int>();
        public int ActiveSpellCount {get{return ActiveSpells.Count;}}
        public int ActiveSpell(int index){return ActiveSpells[index];}
        public int SpellCount {get{return Spells.Count;}}
        public int Spell(int index){return Spells[index];}
        public CoordsObject Coordinates(){return Point;}
        public Vector3Object RawCoordinates(){return Raw;}
        public Vector3Object Offset()=>Container==0 && Values((LongValueKey)218103811)!=0 ? Raw : null;
        public Vector4Object Orientation()=>Container==0 ? Rotation : null;
        public bool Exists(LongValueKey key,out int value)
        {
            if(AppraisedInts!=null&&AppraisedInts.TryGetValue((int)key,out value))return true;
            return Data.TryGetValue((int)key,out value);
        }
        public bool Exists(LongValueKey key){return Exists(key,out var value);}
        public bool Exists(DoubleValueKey key,out double value)
        {
            if(key==DoubleValueKey.ApproachDistance&&UseRadius.HasValue){value=UseRadius.Value;return true;}
            if(key==DoubleValueKey.SalvageWorkmanship&&Workmanship.HasValue){value=Workmanship.Value;return true;}
            return Doubles.TryGetValue((int)key,out value);
        }
        public bool Exists(DoubleValueKey key){return Exists(key,out var value);}
        public bool Exists(BoolValueKey key,out bool value){return Bools.TryGetValue((int)key,out value);}
        public bool Exists(BoolValueKey key){return Exists(key,out var value);}
        public bool Exists(StringValueKey key,out string value)
        {
            if(key==StringValueKey.Name){value=Name;return true;}
            if(key==StringValueKey.SecondaryName&&PluralName!=null){value=PluralName;return true;}
            return Strings.TryGetValue((int)key,out value);
        }
        public bool Exists(StringValueKey key){return Exists(key,out var value);}
        public int Values(LongValueKey key,int fallback){int value;return Exists(key,out value)?value:fallback;}
        public int Values(LongValueKey key){return Values(key,key==LongValueKey.Slot?-1:0);}
        public string Values(StringValueKey key,string fallback)
        {return Exists(key,out var value)?value:fallback;}
        public double Values(DoubleValueKey key,double fallback)
        {return Exists(key,out var value)?value:fallback;}
        public double Values(DoubleValueKey key){return Values(key,0);}
        public bool Values(BoolValueKey key){return Values(key,false);}
        public string Values(StringValueKey key){return Values(key,string.Empty);}
    }
    public class ChangeObjectEventArgs : EventArgs {public WorldObject Changed {get;internal set;}public WorldChangeType Change {get;internal set;}}
    public class CreateObjectEventArgs : EventArgs {public WorldObject New {get;internal set;}}
    public class ReleaseObjectEventArgs : EventArgs {public WorldObject Released {get;internal set;}}
    public abstract class WorldObjectCollectionFilter {}
    public class ByAllFilter : WorldObjectCollectionFilter {}
    public class ByInventoryFilter : WorldObjectCollectionFilter {}
    public class ByLandscapeFilter : WorldObjectCollectionFilter {}
    public class ByCategoryFilter : WorldObjectCollectionFilter
    {
        public int Category {get;set;}
        public ByCategoryFilter(){}
        public ByCategoryFilter(int category){Category=category;}
    }
    public class ByOwnerFilter : WorldObjectCollectionFilter
    {
        public int Owner {get;set;}
        public ByOwnerFilter(){}
        public ByOwnerFilter(int owner){Owner=owner;}
    }
    public class ByNameFilter : WorldObjectCollectionFilter
    {
        public string Name {get;set;}
        public ByNameFilter(){}
        public ByNameFilter(string name){Name=name;}
    }
    public class ByNameSubStringFilter : ByNameFilter {}
    public class ByContainerFilter : WorldObjectCollectionFilter
    {
        public int Container {get;set;}
        public ByContainerFilter(){}
        public ByContainerFilter(int container){Container=container;}
    }
    public class ByObjectClassFilter : WorldObjectCollectionFilter
    {
        public ObjectClass ObjectClass {get;set;}
        public ByObjectClassFilter(){}
        public ByObjectClassFilter(ObjectClass objectClass){ObjectClass=objectClass;}
    }
    public class WorldObjectCollection : DisposableByRefObject,IEnumerable<WorldObject>
    {
        readonly List<WorldObject> all;
        internal IReadOnlyList<WorldObject> Unfiltered=>all;
        List<WorldObject> items;
        readonly Dictionary<Type,Func<WorldObject,bool>> filters=new Dictionary<Type,Func<WorldObject,bool>>();
        IEnumerator<WorldObject> cursor;
        IEnumerator<WorldObject> Cursor=>cursor??(cursor=GetEnumerator());
        public WorldObject Current=>Cursor.Current;
        public bool MoveNext(){return Cursor.MoveNext();}
        public void Reset(){cursor?.Dispose();cursor=null;}
        protected override void Dispose(bool userCalled)
        {
            Reset();
            base.Dispose(userCalled);
        }
        internal WorldObjectCollection(IEnumerable<WorldObject> objects){items=all=objects.ToList();}
        public void SetFilter(WorldObjectCollectionFilter filter)
        {
            if(filter==null)return;
            if(filter is ByAllFilter)filters.Clear();
            else filters[filter.GetType()]=PredicateFor(filter);
            IEnumerable<WorldObject> selected=all;
            foreach(var matches in filters.Values)selected=selected.Where(matches);
            items=filters.Count==0?all:selected.ToList();
            Reset();
        }
        static Func<WorldObject,bool> PredicateFor(WorldObjectCollectionFilter filter)
        {
            // Copy the SDK filter's value at application time. Callers reuse mutable filter objects.
            switch(filter)
            {
                case ByContainerFilter f:
                    int container=f.Container;
                    return o=>o.Container==container;
                case ByObjectClassFilter f:
                    ObjectClass kind=f.ObjectClass;
                    return o=>o.ObjectClass==kind;
                case ByCategoryFilter f:
                    int category=f.Category;
                    return o=>o.Category==category;
                case ByNameSubStringFilter f:
                    string part=f.Name;
                    return o=>WorldFilter.NameContains(o,part);
                case ByNameFilter f:
                    string name=f.Name;
                    return o=>String.Equals(o.Name,name,StringComparison.OrdinalIgnoreCase);
                case ByOwnerFilter f:
                    int owner=f.Owner;
                    return o=>CoreManager.Current.WorldFilter.IsOwnedBy(o,owner);
                case ByInventoryFilter _:
                    int player=CoreManager.Current.CharacterFilter.Id;
                    return o=>CoreManager.Current.WorldFilter.IsOwnedBy(o,player);
                case ByLandscapeFilter _:
                    return o=>o.Container==0;
                default:
                    throw new NotSupportedException("Unsupported world object collection filter "+filter.GetType().Name);
            }
        }
        public int Count {get{return items.Count;}}
        public int Quantity {get{
            int quantity=0;
            foreach(var item in items)quantity+=Math.Max(1,item.Values(LongValueKey.StackCount));
            return quantity;}}
        public WorldObject First {get{return items.FirstOrDefault();}}
        public class Iterator : IEnumerator<WorldObject>
        {
            readonly List<WorldObject> snapshot;
            int next;
            WorldObject current;
            internal Iterator(List<WorldObject> snapshot){this.snapshot=snapshot;}
            // The retail SDK supports reading Current before the first MoveNext.
            public WorldObject Current {get{if(current==null)MoveNext();return current;}}
            object IEnumerator.Current=>Current;
            public bool MoveNext()
            {
                if(next>=snapshot.Count)return false;
                current=snapshot[next++];
                return true;
            }
            public void Reset(){next=0;}
            public void Dispose(){}
        }
        public IEnumerator<WorldObject> GetEnumerator(){return new Iterator(items);}
        IEnumerator IEnumerable.GetEnumerator(){return GetEnumerator();}
    }
    public partial class WorldFilter : IEnumerable<WorldObject>
    {
        internal readonly Dictionary<int,WorldObject> Objects=new Dictionary<int,WorldObject>();
        public event EventHandler<ChangeObjectEventArgs> ChangeObject;
        public event EventHandler<CreateObjectEventArgs> CreateObject;
        public event EventHandler<ReleaseObjectEventArgs> ReleaseObject;
        public event EventHandler ReleaseDone;
        public WorldObject this[int id] {get{WorldObject o;Objects.TryGetValue(id,out o);return o;}}
        public WorldObjectCollection GetByObjectClass(ObjectClass objectClass)
        { return new WorldObjectCollection(Objects.Values.Where(o=>o.ObjectClass==objectClass)); }
        public IEnumerator<WorldObject> GetEnumerator(){return Objects.Values.ToList().GetEnumerator();}
        IEnumerator IEnumerable.GetEnumerator(){return GetEnumerator();}
        public WorldObjectCollection GetByContainer(int id)
        {
            if(OpenVendor!=null&&OpenVendor.MerchantId==id)return new WorldObjectCollection(OpenVendor.Unfiltered);
            return new WorldObjectCollection(Objects.Values.Where(o=>o.Container==id));
        }
        public WorldObjectCollection GetByName(string name){return new WorldObjectCollection(Objects.Values.Where(o=>String.Equals(o.Name,name,StringComparison.OrdinalIgnoreCase)));}
        internal static bool NameContains(WorldObject item,string name)
        {return name!=null && item.Name!=null && item.Name.IndexOf(name,StringComparison.OrdinalIgnoreCase)>=0;}
        public WorldObjectCollection GetByNameSubstring(string name){return new WorldObjectCollection(Objects.Values.Where(o=>NameContains(o,name)));}
        public WorldObjectCollection GetByCategory(int category){return new WorldObjectCollection(Objects.Values.Where(o=>o.Category==category));}
        public WorldObjectCollection GetLandscape(){return GetByContainer(0);}
        public WorldObjectCollection GetAll(){return new WorldObjectCollection(Objects.Values);}
        internal bool IsOwnedBy(WorldObject item,int owner)
        {
            if(owner==0||item.Id==owner)return false;
            // A cycle cannot visit more distinct objects than are present in the snapshot.
            for(int remaining=Objects.Count;item!=null && item.Container!=0 && remaining>0;--remaining)
            {
                if(item.Container==owner)return true;
                item=this[item.Container];
            }
            return false;
        }
        public WorldObjectCollection GetByOwner(int owner)
        {return new WorldObjectCollection(Objects.Values.Where(o=>IsOwnedBy(o,owner)));}
        public WorldObjectCollection GetInventory()
        {
            return GetByOwner(CoreManager.Current.CharacterFilter.Id);
        }
        public double Distance(int id1,int id2,bool use3d)
        {
            var a=this[id1];var b=this[id2];
            if(a?.Point==null||b?.Point==null)return Double.MaxValue;
            double x=a.Point.EastWest-b.Point.EastWest,y=a.Point.NorthSouth-b.Point.NorthSouth;
            double z=use3d?(a.Raw.Z-b.Raw.Z)/240.0:0;
            return Math.Sqrt(x*x+y*y+z*z);
        }
        public double Distance(int id1,int id2){return Distance(id1,id2,false);}
        static bool ManaDiffers(WorldObject old,LongValueKey key,int value)
        {return !old.Exists(key,out var previous)||previous!=value;}
        static bool ClearMana(WorldObject item,LongValueKey key)
        {
            bool removed=item.Data.Remove((int)key);
            return item.AppraisedInts?.Remove((int)key)==true || removed;
        }
        internal void RemoveMana(WorldObject item,LongValueKey key)
        {
            if(ClearMana(item,key))ChangeObject?.Fire(this,new ChangeObjectEventArgs {Changed=item,Change=WorldChangeType.ManaChange});
        }
        internal void SetMana(WorldObject item,LongValueKey key,int value)
        {
            bool changed=ManaDiffers(item,key,value);
            item.AppraisedInts?.Remove((int)key);
            item.Data[(int)key]=value;
            if(changed)ChangeObject?.Fire(this,new ChangeObjectEventArgs {Changed=item,Change=WorldChangeType.ManaChange});
        }
        internal void Update(WorldObject o)
        {
            var old=this[o.Id]??OpenVendor?[o.Id];
            if(old==null)
            {
                o.ApplyPlacement();
                Objects.Add(o.Id,o);
                CreateObject?.Fire(this,new CreateObjectEventArgs {New=o});
                return;
            }
            // Plugins retain references. Preserve identity and appraisal data
            // across position, pack and stack updates.
            bool moved=!old.SamePlacement(o);
            bool resized=old.Values(LongValueKey.StackCount)!=o.Values(LongValueKey.StackCount);
            bool manaChanged=(o.Exists(LongValueKey.CurrentMana,out var mana)&&ManaDiffers(old,LongValueKey.CurrentMana,mana))||
                (o.Exists(LongValueKey.MaximumMana,out var maximum)&&ManaDiffers(old,LongValueKey.MaximumMana,maximum));
            if(o.RemovedMana)manaChanged|=ClearMana(old,LongValueKey.CurrentMana);
            if(o.RemovedMaxMana)manaChanged|=ClearMana(old,LongValueKey.MaximumMana);
            bool positionChanged=old.Raw!=o.Raw||!Equals(old.Rotation,o.Rotation)||old.Values((LongValueKey)218103811)!=o.Values((LongValueKey)218103811);
            old.Name=o.Name;old.Icon=o.Icon;old.ObjectClass=o.ObjectClass;old.Container=o.Container;
            old.Raw=o.Raw;old.Rotation=o.Rotation;old.Point=o.Point;old.Model=o.Model;
            old.Height=o.Height;
            old.GameDataFlags1=o.GameDataFlags1;old.PhysicsDataFlags=o.PhysicsDataFlags;old.Behavior=o.Behavior;
            var physicsState=o.PhysicsState;
            if(physicsState.HasValue)old.PhysicsState=physicsState;
            old.UseRadius=o.UseRadius;old.Workmanship=o.Workmanship;old.PluralName=o.PluralName;
            old.CooldownDuration=o.CooldownDuration;old.PetOwner=o.PetOwner;
            // An unrelated header refresh preserves identification. A changed header quality supersedes an older appraisal.
            if(old.AppraisedInts!=null)
            {
                foreach(var p in old.Data)
                    if(!o.Data.ContainsKey(p.Key))old.AppraisedInts.Remove(p.Key);
                foreach(var p in o.Data)
                    if(!old.Data.TryGetValue(p.Key,out var previous)||p.Value!=previous)old.AppraisedInts.Remove(p.Key);
            }
            old.Data.Clear();
            foreach(var p in o.Data)old.Data[p.Key]=p.Value;
            old.ApplyPlacement();
            if(!Objects.ContainsKey(o.Id)){Objects.Add(o.Id,old);CreateObject?.Fire(this,new CreateObjectEventArgs {New=old});}
            if(!moved&&resized)ChangeObject?.Fire(this,new ChangeObjectEventArgs {Changed=old,Change=WorldChangeType.SizeChange});
            if(positionChanged)Moved(old);
            if(manaChanged)ChangeObject?.Fire(this,new ChangeObjectEventArgs {Changed=old,Change=WorldChangeType.ManaChange});
        }
        internal void StorageChanged(int id)
        {
            var item=this[id];
            if(item!=null)ChangeObject?.Fire(this,new ChangeObjectEventArgs {Changed=item,Change=WorldChangeType.StorageChange});
        }
        internal void Identified(WorldObject o,int? receivedSeconds)
        {
            o.ApplyPlacement();
            CoreManager.Current.IDQueue.DeleteAction(o.Id);
            o.HasIdData=true;
            o.LastIdTime=receivedSeconds??(int)DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            ChangeObject?.Fire(this,new ChangeObjectEventArgs {Changed=o,Change=OpenVendor?[o.Id]==o?WorldChangeType.VendorIdentReceived:WorldChangeType.IdentReceived});
        }
        internal void Remove(int id)
        {
            if(!Objects.TryGetValue(id,out var old))return;
            ReleaseObject?.Fire(this,new ReleaseObjectEventArgs {Released=old});
            old.Dispose();
            Objects.Remove(id);
            ReleaseDone?.Fire(this,EventArgs.Empty);
        }
    }
}
namespace Decal.Filters
{
    public class Entry { public int Id {get;internal set;} public string Name {get;internal set;} }
    public class ComponentType : Entry
    {
        static readonly string[] Names={"Scarab","Herb","Powder","Potion","Talisman","Taper","Pea"};
        static readonly ComponentType[] Types=Names.Select((name,id)=>new ComponentType {Id=id,Name=name}).ToArray();
        public static ComponentType GetById(int id)=>id>=0 && id<Types.Length?Types[id]:null;
        public static ComponentType GetByName(string name)=>Types.FirstOrDefault(t=>String.Equals(t.Name,name,StringComparison.InvariantCultureIgnoreCase));
        public override string ToString()=>Name;
    }
    public class Component : Entry
    {
        public ComponentType Type {get;internal set;}
        public string Word {get;internal set;}
        public int IconId {get;internal set;}
        public int SortKey {get;internal set;}
        public int GestureId {get;internal set;}
        public float GestureSpeed {get;internal set;}
        public float BurnRate {get;internal set;}
    }
    public class Material : Entry {}
    public class Species : Entry {}
    public class Skill : Entry
    {
        public string Description {get;internal set;}
        public int Attribute1Id {get;internal set;}
        public int Attribute2Id {get;internal set;}
        public int AttributeDivisor {get;internal set;}=1;
        public int CreditsToSpecialize {get;internal set;}
        public int CreditsToTrain {get;internal set;}
    }
    public class RawTable<T>
    {
        internal readonly List<T> Rows=new List<T>();
        public int Length {get{return Rows.Count;}}
        public T this[int index] {get{return Rows[index];}}
    }
    public class IdNameTable<T> : RawTable<T> where T:Entry
    {
        public int IndexFromId(int id){return Rows.FindIndex(r=>r.Id==id);}
        public T GetById(int id){return Rows.FirstOrDefault(r=>r.Id==id);}
        public int IndexFromName(string name)=>Rows.FindIndex(r=>String.Equals(r.Name,name,StringComparison.CurrentCultureIgnoreCase));
        public T GetByName(string name){int i=IndexFromName(name);return i<0?null:Rows[i];}
    }
    public class SpellSchool : Entry
    {
        static readonly string[] Names={"","War Magic","Life Magic","Item Enchantment","Creature Enchantment","Void Magic"};
        static readonly SpellSchool[] Schools=Names.Select((name,id)=>new SpellSchool {Id=id,Name=name}).ToArray();
        public static SpellSchool GetById(int id)=>id>0 && id<Schools.Length?Schools[id]:null;
        public static SpellSchool GetByName(string name)=>Schools.Skip(1).FirstOrDefault(s=>String.Equals(s.Name,name,StringComparison.InvariantCultureIgnoreCase));
        public override string ToString()=>Name;
    }
    public class SpellComponentIDs : RawTable<int> {}
    public partial class Spell : Entry
    {
        public int Flags {get;internal set;}
        public SpellSchool School {get;internal set;}
        public int Family {get;internal set;}
        public int Difficulty {get;internal set;}
        public double Duration {get;internal set;}
        public float Unknown1 {get;internal set;}
        public float Unknown2 {get;internal set;}
        public bool IsFellowship {get;internal set;}
        public bool IsOffensive {get;internal set;}
        public bool IsUntargetted {get;internal set;}
        public SpellComponentIDs ComponentIDs {get;}=new SpellComponentIDs();
    }
    public class SpellTable : IdNameTable<Spell> {}
    public class SkillTable : IdNameTable<Skill> {}
    public class ComponentTable : IdNameTable<Component> {}
    public class MaterialTable : IdNameTable<Material> {}
    public class SpeciesTable : IdNameTable<Species> {}
    public class FileService : FilterBase
    {
        public SpellTable SpellTable {get;}=new SpellTable();
        public SkillTable SkillTable {get;}=new SkillTable();
        public ComponentTable ComponentTable {get;}=new ComponentTable();
        public MaterialTable MaterialTable {get;}=new MaterialTable();
        public SpeciesTable SpeciesTable {get;}=new SpeciesTable();
        internal int CellId;
        internal byte[] CellData;
        public byte[] GetCellFile(int id){return id==CellId?CellData:null;}
        public byte[] GetPortalFile(int id){return DesktopContext.ReadPortal(id);}
    }
}

using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;

namespace Decal.Adapter.Wrappers
{
    public partial class HooksWrapper
    {
        public void AddAttributeExperience(AttributeType attribute,int experience)
        {
            int id=(int)attribute;
            if(id>=7 && id<=12)id-=6;
            if(id>=1 && id<=6 && experience>0)Companion.Request("RAISEATTR",id,experience);
        }
        public void AddVitalExperience(VitalType vital,int experience)
        {
            int id=(int)vital;
            if(id<1 || id>9 || experience<=0)return;
            // The network uses the maximum vital IDs 1, 3 and 5.
            Companion.Request("RAISEVITAL",id>6?(id-7)*2+1:((id-1)/2)*2+1,experience);
        }
        public void AddSkillExperience(SkillType skill,int experience)
        {
            int id=(int)skill;
            if(id>=56 && id<=104)id-=50;
            if(id>0 && id<=54 && experience>0)Companion.Request("RAISESKILL",id,experience);
        }
    }
    public class AccountCharInfo : MarshalByRefObject
    {
        public int Index {get;internal set;}
        public int Id {get;internal set;}
        public string Name {get;internal set;}
    }
    public class AllegianceInfoWrapper : MarshalByRefObject,IDisposable
    {
        public int Id {get;internal set;}
        public int Gender {get;internal set;}
        public string Name {get;internal set;}
        public int Race {get;internal set;}
        public int Rank {get;internal set;}
        public void Dispose(){}
    }
    public class AttributeInfoWrapper : MarshalByRefObject,IDisposable
    {
        public int Base {get;internal set;}
        public int Buffed {get;internal set;}
        public int Creation {get;internal set;}
        public int Exp {get;internal set;}
        public string Name {get;internal set;}
        public void Dispose(){}
    }
    public partial class SkillInfoWrapper
    {
        public int Base {get;internal set;}
        public int Current {get;internal set;}
        public int Increment {get;internal set;}
        public int XP {get;internal set;}
        public string Name {get;internal set;}
    }
    public partial class CharacterFilter
    {
        public IndexedCollection<CharFilterIndex,int,AccountCharInfo> Characters {get;}=new IndexedCollection<CharFilterIndex,int,AccountCharInfo>();
        internal readonly Dictionary<int,int> Properties=new Dictionary<int,int>();
        public int GetCharProperty(int key)=>Properties.TryGetValue(key,out var value)?value:0;
        internal void LoadRoster(string[] fields,int start,int step)
        {
            Characters.Values.Clear();
            for(int i=start;i+1<fields.Length;i+=step)
            {
                int index=Characters.Count;
                Characters.Values[index]=new AccountCharInfo {Index=index,Id=int.Parse(fields[i]),Name=DecalHost.Decode(fields[i+1])};
            }
        }
        public IndexedCollection<CharFilterIndex,CharFilterAttributeType,int> EffectiveAttribute {get;}=new IndexedCollection<CharFilterIndex,CharFilterAttributeType,int>();
        public IndexedCollection<CharFilterIndex,CharFilterSkillType,int> EffectiveSkill {get;}=new IndexedCollection<CharFilterIndex,CharFilterSkillType,int>();
        public IndexedCollection<CharFilterIndex,CharFilterAttributeType,AttributeInfoWrapper> Attributes {get;}=new IndexedCollection<CharFilterIndex,CharFilterAttributeType,AttributeInfoWrapper>();
        public IndexedCollection<CharFilterIndex,CharFilterVitalType,SkillInfoWrapper> Vitals {get;}=new IndexedCollection<CharFilterIndex,CharFilterVitalType,SkillInfoWrapper>();
        public ReadOnlyCollection<int> Augmentations {get;internal set;}=new List<int>().AsReadOnly();
        public DateTime Birth {get;internal set;}=new DateTime(1970,1,1);
        public int Burden {get;internal set;}
        public int BurdenUnits {get;internal set;}
        public int CharacterOptions {get;private set;}
        public event EventHandler<SettingsEventArgs> ChangeSettings;
        public event EventHandler<ChangeSettingsFlagsEventArgs> ChangeSettingsFlags;
        public event EventHandler<ChangeOptionEventArgs> ChangeOption;
        public event EventHandler<ChangeSpellbarEventArgs> ChangeSpellbar;
        readonly ReadOnlyCollection<int>[] bars=new ReadOnlyCollection<int>[8];
        public ReadOnlyCollection<int> SpellBar(int barNumber)
        {
            // The managed retail SDK checks 0..6 even though the protocol carries eight bars.
            if(barNumber<0||barNumber>6)throw new ArgumentOutOfRangeException(nameof(barNumber),barNumber,"barNumber must be between 0 and 6 inclusive");
            return bars[barNumber]??(bars[barNumber]=Array.AsReadOnly(Array.Empty<int>()));
        }
        internal void LoadBars(MessageStruct options)
        {
            for(int i=0;i<bars.Length;i++)
            {
                var entries=options.Struct("tab"+(i+1));
                if(entries==null)continue;
                var bar=new List<int>();
                for(int j=0;j<entries.Count;j++)bar.Add(entries.Struct(j).Value<int>("spell"));
                bars[i]=bar.AsReadOnly();
            }
        }
        internal void EditBar(int tab,int slot,int spell,bool add)
        {
            if(tab<0||tab>=bars.Length||spell==0)return;
            var items=bars[tab]==null?new List<int>():new List<int>(bars[tab]);
            if(add)
            {
                if(slot<0||slot>items.Count)return;
                items.Insert(slot,spell);
            }
            else
            {
                slot=items.IndexOf(spell);
                if(slot<0)return;
                items.RemoveAt(slot);
            }
            bars[tab]=items.AsReadOnly();
            ChangeSpellbar?.Fire(this,new ChangeSpellbarEventArgs {Type=add?AddRemoveEventType.Add:AddRemoveEventType.Delete,Tab=tab,Slot=slot,SpellId=spell});
        }
        internal void Options(int options,int flags)
        {
            bool firstChanged=CharacterOptions!=options,secondChanged=CharacterOptionFlags!=flags;
            CharacterOptions=options;CharacterOptionFlags=flags;
            if(!InWorld)return;
            if(firstChanged)ChangeSettings?.Fire(this,new SettingsEventArgs {Setting=options});
            if(secondChanged)ChangeSettingsFlags?.Fire(this,new ChangeSettingsFlagsEventArgs {Settings=flags});
        }
        internal void OptionChanged(int key,int value)
        {ChangeOption?.Fire(this,new ChangeOptionEventArgs {Option=key,Value=value});}
        public int Deaths {get;internal set;}
        public int Followers {get;internal set;}
        public int MonarchFollowers {get;private set;}
        public AllegianceInfoWrapper Monarch {get;private set;}
        public AllegianceInfoWrapper Patron {get;private set;}
        public IndexedCollection<CharFilterIndex,int,AllegianceInfoWrapper> Vassals {get;}=new IndexedCollection<CharFilterIndex,int,AllegianceInfoWrapper>();
        internal void ReadAllegiance(string[] fields)
        {
            var vassals=new List<AllegianceInfoWrapper>();
            AllegianceInfoWrapper monarch=null,patron=null;
            int total=int.Parse(fields[1]);
            for(int i=2;i<fields.Length;i++)
            {
                var parts=fields[i].Split(':');
                var member=new AllegianceInfoWrapper {Id=int.Parse(parts[1]),Race=int.Parse(parts[2]),Gender=int.Parse(parts[3]),
                    Rank=int.Parse(parts[4]),Name=DecalHost.Decode(parts[5])};
                switch(parts[0])
                {
                    case "M":monarch=member;break;
                    case "P":patron=member;break;
                    case "V":vassals.Add(member);break;
                }
            }
            Monarch=monarch;Patron=patron;MonarchFollowers=total;
            Vassals.Values.Clear();
            foreach(var member in vassals)Vassals.Values.Add(Vassals.Count,member);
        }
        public string Gender {get;internal set;}="";
        public string Race {get;internal set;}="";
        public int SkillPoints {get;internal set;}
        public int Vitae {get;internal set;}
        public int Health=>CoreManager.Current.Actions.Vital[(VitalType)2];
        public int Stamina=>CoreManager.Current.Actions.Vital[(VitalType)4];
        public int Mana=>CoreManager.Current.Actions.Vital[(VitalType)6];
        internal void ResetDetails()
        {
            CharacterOptions=0;
            Properties.Clear();
            Characters.Values.Clear();
            Array.Clear(bars,0,bars.Length);
            Attributes.Values.Clear();Vitals.Values.Clear();Augmentations=new List<int>().AsReadOnly();
            EffectiveAttribute.Values.Clear();EffectiveSkill.Values.Clear();
            Monarch=null;Patron=null;MonarchFollowers=0;Vassals.Values.Clear();
            Birth=new DateTime(1970,1,1);Burden=BurdenUnits=Deaths=Followers=SkillPoints=Vitae=0;
            Gender=Race="";
        }
        internal void Details(string[] f)
        {
            Birth=new DateTime(1970,1,1).AddSeconds(uint.Parse(f[1]));
            Burden=int.Parse(f[2]);BurdenUnits=int.Parse(f[3]);Deaths=int.Parse(f[4]);Followers=int.Parse(f[5]);
            Gender=DecalHost.Decode(f[6]);Race=DecalHost.Decode(f[7]);SkillPoints=int.Parse(f[8]);
            UnassignedXP=long.Parse(f[9]);Vitae=int.Parse(f[10]);
            Augmentations=f.Skip(11).Select(int.Parse).ToList().AsReadOnly();
        }
    }
}

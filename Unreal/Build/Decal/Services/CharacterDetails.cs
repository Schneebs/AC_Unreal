using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;

namespace Decal.Adapter.Wrappers
{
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
        public IndexedCollection<CharFilterIndex,CharFilterAttributeType,int> EffectiveAttribute {get;}=new IndexedCollection<CharFilterIndex,CharFilterAttributeType,int>();
        public IndexedCollection<CharFilterIndex,CharFilterSkillType,int> EffectiveSkill {get;}=new IndexedCollection<CharFilterIndex,CharFilterSkillType,int>();
        public IndexedCollection<CharFilterIndex,CharFilterAttributeType,AttributeInfoWrapper> Attributes {get;}=new IndexedCollection<CharFilterIndex,CharFilterAttributeType,AttributeInfoWrapper>();
        public IndexedCollection<CharFilterIndex,CharFilterVitalType,SkillInfoWrapper> Vitals {get;}=new IndexedCollection<CharFilterIndex,CharFilterVitalType,SkillInfoWrapper>();
        public ReadOnlyCollection<int> Augmentations {get;internal set;}=new List<int>().AsReadOnly();
        public DateTime Birth {get;internal set;}=new DateTime(1970,1,1);
        public int Burden {get;internal set;}
        public int BurdenUnits {get;internal set;}
        public int CharacterOptions=>CharacterOptionFlags;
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

using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;

namespace Decal.Adapter.Wrappers
{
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
        public IndexedCollection<CharFilterIndex,CharFilterAttributeType,AttributeInfoWrapper> Attributes {get;}=new IndexedCollection<CharFilterIndex,CharFilterAttributeType,AttributeInfoWrapper>();
        public IndexedCollection<CharFilterIndex,CharFilterVitalType,SkillInfoWrapper> Vitals {get;}=new IndexedCollection<CharFilterIndex,CharFilterVitalType,SkillInfoWrapper>();
        public ReadOnlyCollection<int> Augmentations {get;internal set;}=new List<int>().AsReadOnly();
        public DateTime Birth {get;internal set;}=new DateTime(1970,1,1);
        public int Burden {get;internal set;}
        public int BurdenUnits {get;internal set;}
        public int CharacterOptions=>CharacterOptionFlags;
        public int Deaths {get;internal set;}
        public int Followers {get;internal set;}
        public string Gender {get;internal set;}="";
        public string Race {get;internal set;}="";
        public int SkillPoints {get;internal set;}
        public long UnassignedXP {get;internal set;}
        public int Vitae {get;internal set;}
        public int Health=>CoreManager.Current.Actions.Vital[(VitalType)2];
        public int Stamina=>CoreManager.Current.Actions.Vital[(VitalType)4];
        public int Mana=>CoreManager.Current.Actions.Vital[(VitalType)6];
        internal void ResetDetails()
        {
            Attributes.Values.Clear();Vitals.Values.Clear();Augmentations=new List<int>().AsReadOnly();
            Birth=new DateTime(1970,1,1);Burden=BurdenUnits=Deaths=Followers=SkillPoints=Vitae=0;
            UnassignedXP=0;Gender=Race="";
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

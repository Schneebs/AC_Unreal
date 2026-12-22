using Decal.Adapter;

namespace Decal.Interop.SpellFilter
{
    public interface ISpell
    {
        int SpellID {get;}
        string Name {get;}
        string Description {get;}
        int SpellSchool {get;}
        int Icon {get;}
        int Flags {get;}
        int ManaCost {get;}
        int Difficulty {get;}
        int SpellType {get;}
        double Duration {get;}
        int TargetMask {get;}
        float Speed {get;}
        int SortOrder {get;}
        int EffectOnCaster {get;}
        int EffectOnTarget {get;}
    }
    public interface Spell : ISpell {}
    public interface ISpells
    {
        Spell get_SpellByID(int id);
        Spell get_SpellByName(string name);
        bool get_SpellKnown(int id);
        string Server {get;}
    }
    public interface Spells : ISpells {}

    // Legacy plugins construct this coclass directly. Use the same local DAT
    // and current character as Core.FileService, with no retail COM activation.
    public class SpellsClass : Spells
    {
        static global::Decal.Filters.SpellTable Table=>
            ((global::Decal.Filters.FileService)CoreManager.Current.FileService).SpellTable;
        public Spell get_SpellByID(int id)=>Table.GetById(id);
        public Spell get_SpellByName(string name)=>Table.GetByName(name);
        public bool get_SpellKnown(int id)=>CoreManager.Current.CharacterFilter.IsSpellKnown(id);
        public string Server=>CoreManager.Current.CharacterFilter.Server;
    }
}

namespace Decal.Filters
{
    using Interop.SpellFilter;

    public partial class Spell : Interop.SpellFilter.Spell
    {
        int ISpell.SpellID=>Id;
        int ISpell.SpellSchool=>School?.Id??0;
        int ISpell.Icon=>IconId;
        int ISpell.ManaCost=>Mana;
        int ISpell.SpellType=>Type;
        int ISpell.SortOrder=>SortKey;
        int ISpell.EffectOnCaster=>CasterEffect;
        int ISpell.EffectOnTarget=>TargetEffect;
    }
}

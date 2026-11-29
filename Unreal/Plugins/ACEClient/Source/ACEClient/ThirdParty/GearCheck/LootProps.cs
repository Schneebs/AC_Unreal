// The Infinite Leaftide loot properties: the tier 11+ numbers the server sends in every appraisal (ACECustom
// ZoneLootProps, owner 2026-10-26), plus the older custom ids loot rules use. One table, shared by the loot builder
// and anything that shows these ids by name. The ids are fixed by the server and never renumbered.
using System.Collections.Generic;
using System.Linq;

namespace UtilityBelt.Lib.Leaftide {
    public enum LootPropType { Int, Float }

    /// <summary>What a gear modifier can appear on.</summary>
    public enum LootSlotKind { Any, ArmorOnly, JewelryOnly, Special }

    public sealed class LootProp {
        public int Id;
        public LootPropType Type;
        public string Name;
        /// <summary>How the value reads: "", "%" (a 0-1 fraction shown as a percent), "x", "tenths of %", "rank".</summary>
        public string Unit = "";
        public string Description = "";
        public override string ToString() => Name;
    }

    /// <summary>One tier 11+ modifier line (gear) or card (weapon), with the ids of its value and grade.</summary>
    public sealed class LootModifier {
        public int Key;
        public string Name;
        public string Short;
        public LootPropType ValueType;
        public int ValueId;
        /// <summary>0 when the modifier has no grade (on/off specials, Reinforced).</summary>
        public int GradeId;
        public LootSlotKind Slots;
        /// <summary>Slot specials: the coverage bit of the one slot it rolls on.</summary>
        public int SpecialCoverage;
        public string Unit = "";
        public bool Trash;
        public bool Weapon => Key < 0;
        public bool HasGrade => GradeId != 0;
        public override string ToString() => Name;
    }

    public static class LootProps {
        public const int GearValueBase = 58000;
        public const int WeaponValueBase = 58100;
        public const int GearGradeBase = 58500;
        public const int WeaponGradeBase = 58600;
        public const int GearGrade = 58900;
        public const int PropertiesUsed = 58901;
        public const int PropertiesLimit = 58902;
        public const int SlayerAllCreatures = 58903;
        public const int Version = 58999;

        // older custom ids, sent before the 58000 block existed
        public const int WeaponGrade = 9060;
        public const int WeaponTier = 9061;
        public const int GearTier = 50109;
        public const int Rare = 51100;
        public const int RareFoundTier = 51101;
        public const int SplitArrowCount = 9031;

        // retail ids loot rules use alongside them
        public const int Coverage = 218103821;
        public const int EquipableSlots = 218103822;
        public const int SlayerCreatureType = 166;
        public const int Cleaving = 292;
        public const int ImbuedEffect = 179;
        /// <summary>PropertyInt.WeaponType; 11 = two-handed.</summary>
        public const int WeaponType = 353;
        public const int TwoHandedType = 11;

        private static readonly List<LootModifier> modifiers = new List<LootModifier>();
        private static readonly Dictionary<int, LootProp> byId = new Dictionary<int, LootProp>();

        static LootProps() {
            // gear lines (server ZoneModifiers catalog keys)
            Gear(19, "Max Health", "HP");
            Gear(25, "Armor Level", "AL", LootSlotKind.ArmorOnly, trash: true);
            Gear(28, "Damage Rating", "DR");
            Gear(29, "Crit Damage Rating", "CDR");
            Gear(31, "Healing Boost", "Heal");
            Gear(32, "Spell Duration", "Dur", trash: true);
            Gear(33, "Crit Chance", "Crit");
            Gear(41, "Fortify Vitals", "FortV", LootSlotKind.Special, special: 0x4000, unit: "%");          // helm
            Gear(42, "Battle Mending", "Mend", LootSlotKind.Special, special: 0x400, graded: false);         // chest
            Gear(43, "All Attributes", "Attr");
            Gear(44, "Pct HP Damage", "%HP", LootSlotKind.Special, special: 0x8000, unit: "tenths of %");    // gauntlets
            Gear(45, "Cheat Death", "Cheat", LootSlotKind.Special, special: 0x10000, graded: false);         // boots
            Gear(46, "Regeneration", "Regen", LootSlotKind.Special, special: 0x2000, unit: "%");             // bracers
            Gear(47, "Max Health Pct", "HP%", unit: "%");
            Gear(48, "Life on Hit", "LoH", LootSlotKind.JewelryOnly, unit: "%");
            Gear(49, "Reinforced", "Reinf", LootSlotKind.ArmorOnly, graded: false, unit: "rank");
            Gear(50, "Damage Resist", "DRes");
            Gear(51, "Crit Damage Resist", "CDRes");
            Gear(52, "Crit Resist", "CRes");
            Gear(53, "Nether Resist", "NRes");
            Gear(54, "Cast on Strike", "CoS", LootSlotKind.JewelryOnly, unit: "% power");

            // weapon cards (server weapon record keys)
            Card(-11, "Biting Strike", "Bite", "%");
            Card(-12, "Armor Rend", "ARend", "%");
            Card(-13, "Rend Power", "Rend", "");
            Card(-14, "Slayer", "Slay", "x");
            Card(-15, "Shield Cleave", "SCleave", "%");
            Card(-16, "Crushing Blow", "Crush", "x");
            Card(-17, "Proc Arc Damage", "Arc", "");
            Card(-18, "Proc Ring Damage", "Ring", "");
            Card(-19, "Spell Armor Rend", "SARend", "%");

            Add(GearGrade, LootPropType.Int, "Gear Grade", "", "Average grade of the rolled lines, 0-1000 (S = 1000)");
            Add(PropertiesUsed, LootPropType.Int, "Properties Used", "", "\"Properties: X of Y\" - X");
            Add(PropertiesLimit, LootPropType.Int, "Properties Limit", "", "\"Properties: X of Y\" - Y");
            Add(SlayerAllCreatures, LootPropType.Int, "All Creatures Slayer", "", "1 on an All Creatures slayer");
            Add(Version, LootPropType.Int, "Loot Props Version", "", "On every tier 11+ item once the server sends these properties");
            Add(WeaponGrade, LootPropType.Int, "Weapon Grade", "", "Weapon quality roll, 0-1000 (S = 1000)");
            Add(WeaponTier, LootPropType.Int, "Weapon Tier", "", "");
            Add(GearTier, LootPropType.Int, "Gear Tier", "", "");
            Add(Rare, LootPropType.Int, "Rare", "", "1 Pristine, 2 Ascendant");
            Add(RareFoundTier, LootPropType.Int, "Rare Found In Tier", "", "");
            Add(SplitArrowCount, LootPropType.Int, "Split Arrow Count", "", "");
        }

        private static void Gear(int key, string name, string shortName, LootSlotKind slots = LootSlotKind.Any, int special = 0,
            bool graded = true, bool trash = false, string unit = "") {
            var m = new LootModifier {
                Key = key, Name = name, Short = shortName, ValueType = LootPropType.Int,
                ValueId = GearValueBase + key, GradeId = graded ? GearGradeBase + key : 0,
                Slots = slots, SpecialCoverage = special, Unit = unit, Trash = trash,
            };
            modifiers.Add(m);
            Add(m.ValueId, LootPropType.Int, name, unit, "Gear line value");
            if (graded)
                Add(m.GradeId, LootPropType.Int, name + " Grade", "", "Gear line grade, 0-1000");
        }

        private static void Card(int key, string name, string shortName, string unit) {
            var m = new LootModifier {
                Key = key, Name = name, Short = shortName, ValueType = LootPropType.Float,
                ValueId = WeaponValueBase - key, GradeId = WeaponGradeBase - key, Unit = unit,
            };
            modifiers.Add(m);
            Add(m.ValueId, LootPropType.Float, name, unit, "Weapon card value");
            Add(m.GradeId, LootPropType.Int, name + " Grade", "", "Weapon card grade, 0-1000");
        }

        private static void Add(int id, LootPropType type, string name, string unit, string description) {
            byId[id] = new LootProp { Id = id, Type = type, Name = name, Unit = unit, Description = description };
        }

        public static IReadOnlyList<LootModifier> Modifiers => modifiers;
        public static IEnumerable<LootModifier> GearModifiers => modifiers.Where(m => !m.Weapon);
        public static IEnumerable<LootModifier> WeaponCards => modifiers.Where(m => m.Weapon);
        public static IEnumerable<LootProp> All => byId.Values.OrderBy(p => p.Id);

        public static LootModifier Modifier(int key) => modifiers.FirstOrDefault(m => m.Key == key);

        public static bool TryGet(int id, out LootProp prop) => byId.TryGetValue(id, out prop);

        /// <summary>The name of a loot property id, or null when it is not one.</summary>
        public static string NameOf(int id) => byId.TryGetValue(id, out var p) ? p.Name : null;

        /// <summary>Weapon Grade / Gear Grade letter for a 0-1000 grade, on the server's Weapon Grade scale.</summary>
        public static string GradeLetter(int grade) {
            if (grade >= 1000) return "S";
            if (grade >= 967) return "A+";
            if (grade >= 933) return "A";
            if (grade >= 900) return "A-";
            if (grade >= 867) return "B+";
            if (grade >= 833) return "B";
            if (grade >= 800) return "B-";
            if (grade >= 750) return "C+";
            if (grade >= 700) return "C";
            if (grade >= 650) return "C-";
            if (grade >= 600) return "D+";
            if (grade >= 550) return "D";
            if (grade >= 500) return "D-";
            if (grade >= 333) return "F+";
            if (grade >= 167) return "F";
            return "F-";
        }

        /// <summary>Grade letters and the lowest grade each starts at, best first.</summary>
        public static readonly (string Letter, int Min)[] GradeSteps = {
            ("S", 1000), ("A+", 967), ("A", 933), ("A-", 900), ("B+", 867), ("B", 833), ("B-", 800), ("C+", 750),
            ("C", 700), ("C-", 650), ("D+", 600), ("D", 550), ("D-", 500), ("F+", 333), ("F", 167), ("F-", 0),
        };
    }
}

// What the gear-upgrade design needs to know about one item, worked out from a detached copy of its properties. Pure: no game
// calls, so it can be tested outside the client. It reports what the item says and where its sources disagree; it never
// decides anything about looting.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.RegularExpressions;

namespace UtilityBelt.Lib.Leaftide {
    public enum GearCategory { None, Bracelet, Ring, Trinket, Necklace, Armor, Underclothes, Shield, Cloak }

    public static class GearCategories {
        private const int NeckSlot = 0x8000, WristSlots = 0x30000, FingerSlots = 0xC0000, TrinketSlot = 0x4000000;
        private const int ShieldSlot = 0x200000, CloakSlot = 0x8000000;
        /// <summary>Coverage bits of the under layer: upper legs, lower legs, chest, abdomen, upper arms, lower arms.</summary>
        private const int UnderclothesCoverage = 0x7E;

        /// <summary>The category from the object class, the slots it can go in, and its coverage. Weapons and everything else are None.</summary>
        public static GearCategory Of(int objectClass, int equipableSlots, int coverage) {
            if (objectClass == 4) {
                if ((equipableSlots & WristSlots) == WristSlots) return GearCategory.Bracelet;
                if ((equipableSlots & FingerSlots) == FingerSlots) return GearCategory.Ring;
                if ((equipableSlots & TrinketSlot) != 0) return GearCategory.Trinket;
                if ((equipableSlots & NeckSlot) != 0) return GearCategory.Necklace;
                return GearCategory.None;
            }
            if (objectClass != 2 && objectClass != 3) return GearCategory.None;
            if ((equipableSlots & CloakSlot) != 0) return GearCategory.Cloak;
            if (objectClass == 2 && (equipableSlots & ShieldSlot) != 0) return GearCategory.Shield;
            if (coverage == 0) return GearCategory.None;
            return objectClass == 3 && (coverage & ~UnderclothesCoverage) == 0 ? GearCategory.Underclothes : GearCategory.Armor;
        }
    }

    public enum GearDataFormat { Unappraised, Numeric, Text, Retail }

    public sealed class GearProbeResult {
        public GearCategory Category;
        public GearDataFormat Format;
        public int LootPropsVersion;
        public bool ZoneLocked;
        public int OffHereLines, TinkeredLines;
        /// <summary>Lines the text lists while the numeric block, which should be complete, leaves them out.</summary>
        public List<string> TextOnly = new List<string>();
        /// <summary>Lines in the numeric block that the text does not list.</summary>
        public List<string> NumericOnly = new List<string>();
        /// <summary>Lines where the two sources give different values.</summary>
        public List<string> ValueMismatch = new List<string>();
        /// <summary>Lines whose name is not in LootProps: a retired or newer line this build cannot read.</summary>
        public List<string> UnknownLines = new List<string>();
    }

    public static class GearProbe {
        private const string SectionHeader = "Modifiers:";
        private const string Bullet = "- ";
        private const string ZoneLockedLine = "Zone Locked";
        private const string OffMarker = "(off here)";
        private static readonly Regex TinkeredRegex = new Regex(@"\(([+-]\d+) tinkered\)", RegexOptions.Compiled);
        private static readonly Regex ValueRegex = new Regex(@"^\+?(\d+)", RegexOptions.Compiled);
        // Longest first, so "Max Health Pct" is not read as "Max Health" with a value of "Pct".
        private static readonly LootModifier[] GearLines = LootProps.GearModifiers.OrderByDescending(m => m.Name.Length).ToArray();

        public static GearProbeResult Analyze(int objectClass, bool appraised, IDictionary<int, int> ints, string useText, string description) {
            int Int(int key) => ints != null && ints.TryGetValue(key, out var v) ? v : 0;
            var result = new GearProbeResult {
                Category = GearCategories.Of(objectClass, Int(LootProps.EquipableSlots), Int(LootProps.Coverage)),
                LootPropsVersion = Int(LootProps.Version),
            };
            if (!appraised) {
                result.Format = GearDataFormat.Unappraised;
                return result;
            }
            var bullets = Bullets(useText);
            if (bullets.Count == 0)
                bullets = Bullets(description);
            result.Format = result.LootPropsVersion >= 1 ? GearDataFormat.Numeric : bullets.Count > 0 ? GearDataFormat.Text : GearDataFormat.Retail;

            var listed = new HashSet<int>();
            foreach (var bullet in bullets) {
                if (bullet.StartsWith(ZoneLockedLine, StringComparison.Ordinal)) { result.ZoneLocked = true; continue; }
                if (bullet.StartsWith("Gear Grade:", StringComparison.Ordinal) || bullet.StartsWith("Properties:", StringComparison.Ordinal) || bullet.StartsWith("Tainted:", StringComparison.Ordinal))
                    continue;
                var line = GearLines.FirstOrDefault(m => bullet == m.Name || bullet.StartsWith(m.Name + " ", StringComparison.Ordinal));
                if (line == null) { result.UnknownLines.Add(bullet); continue; }
                listed.Add(line.Key);
                bool off = bullet.Contains(OffMarker);
                if (off) result.OffHereLines++;
                var tinkered = TinkeredRegex.Match(bullet);
                if (tinkered.Success) result.TinkeredLines++;
                if (result.LootPropsVersion < 1)
                    continue;
                if (!ints.TryGetValue(line.ValueId, out var number) || number <= 0) { result.TextOnly.Add(line.Name); continue; }
                // the property includes the tinker; the text shows the roll and the tinker apart. Under a zone lock the text prints +0, so it says nothing
                var value = ValueRegex.Match(bullet.Substring(line.Name.Length).Trim());
                if (off || result.ZoneLocked || !value.Success)
                    continue;
                int shown = int.Parse(value.Groups[1].Value, CultureInfo.InvariantCulture);
                if (tinkered.Success)
                    shown += int.Parse(tinkered.Groups[1].Value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture);
                if (shown != number)
                    result.ValueMismatch.Add(line.Name + ": text " + shown.ToString(CultureInfo.InvariantCulture) + ", numeric " + number.ToString(CultureInfo.InvariantCulture));
            }
            if (result.LootPropsVersion >= 1 && bullets.Count > 0)
                foreach (var m in LootProps.GearModifiers)
                    if (!listed.Contains(m.Key) && Int(m.ValueId) > 0)
                        result.NumericOnly.Add(m.Name);
            return result;
        }

        private static List<string> Bullets(string text) {
            var bullets = new List<string>();
            if (string.IsNullOrEmpty(text))
                return bullets;
            bool inSection = false;
            foreach (var raw in text.Split('\n')) {
                string line = raw.Trim();
                if (!inSection) { inSection = line == SectionHeader; continue; }
                if (!line.StartsWith(Bullet, StringComparison.Ordinal)) break;
                bullets.Add(line.Substring(Bullet.Length));
            }
            return bullets;
        }
    }
}

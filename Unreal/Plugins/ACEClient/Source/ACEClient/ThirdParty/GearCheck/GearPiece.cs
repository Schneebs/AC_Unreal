// One piece of armor, clothing or jewelry as plain data: what it gives right now, read from a detached copy of its properties.
// Pure: no game calls, so it can be saved, compared and tested outside the client. A stat that cannot be known is listed in
// Unknown and is never read as zero.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.RegularExpressions;

namespace UtilityBelt.Lib.Leaftide {
    /// <summary>One wield requirement: the server's type, what it checks, and the value needed.</summary>
    public sealed class WieldGate {
        public int Type, Key;
        public long Value;
        public const int Int64Stat = 13;
    }

    public sealed class GearPiece {
        public int ObjectId, ObjectClass, EquipableSlots, EquippedSlots, Coverage, Tier, SetId, CloakProc;
        public int PropertiesUsed = -1, PropertiesLimit = -1;
        public string Name = "";
        public GearCategory Category;
        public GearDataFormat Format;
        /// <summary>Catalog key (LootProps gear modifier) -> what the piece gives now, tinkers included.</summary>
        public Dictionary<int, int> Stats = new Dictionary<int, int>();
        /// <summary>Catalog key -> the rolled band, where the text gives one.</summary>
        public Dictionary<int, int[]> Bands = new Dictionary<int, int[]>();
        /// <summary>Catalog keys the piece has but whose value cannot be known from this appraisal.</summary>
        public HashSet<int> Unknown = new HashSet<int>();
        public List<int> Spells = new List<int>();
        public List<WieldGate> Gates = new List<WieldGate>();
        /// <summary>Why the piece cannot be judged at all; null when it can.</summary>
        public string Incomplete;
        /// <summary>Things worth a reader's attention that do not stop the comparison.</summary>
        public List<string> Warnings = new List<string>();
        /// <summary>Retail gear with spells or effect text this model does not value, such as Paragon levels.</summary>
        public bool HasUnmodeledEffects;

        /// <summary>The appraisal these numbers came from, kept in a saved baseline so a later build can read it again.</summary>
        public int LastIdTime;
        public Dictionary<int, int> RawInts;
        public string RawUse, RawDescription;

        public int Stat(int key) => Stats.TryGetValue(key, out var value) ? value : 0;
    }

    public static class GearReader {
        // Armor Level is only the rolled line. The total (prop 28) includes the wearer's armor buff on worn pieces and not on spare
        // ones, about 3,240 apart on a real character, so comparing totals would show a loss on every spare piece.
        private const int EquippedSlotsProp = 10, SetProp = 265, CloakProcProp = 58904;
        private const string SectionHeader = "Modifiers:", Bullet = "- ", ZoneLockedLine = "Zone Locked", OffMarker = "(off here)";

        // Retail ratings use the same units as the lines that stamp these properties on tier 11+ gear (server ZoneModifiers).
        private static readonly Dictionary<int, int> RetailRatings = new Dictionary<int, int> {
            { 370, 28 }, { 371, 50 }, { 372, 33 }, { 373, 52 }, { 374, 29 }, { 375, 51 }, { 376, 31 }, { 377, 53 }, { 379, 19 },
        };
        private static readonly int[][] GateProps = { new[] { 158, 159, 160 }, new[] { 270, 271, 272 }, new[] { 273, 274, 275 }, new[] { 276, 277, 278 } };

        // server PropertyInt64 LumAug*Count
        private static readonly Dictionary<string, int> AugGateKeys = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase) {
            { "Creature", 9007 }, { "Item", 9008 }, { "Life", 9009 }, { "Void", 9010 }, { "War", 9011 },
        };
        private static readonly Regex TextGateRegex = new Regex(@"^Wield requires: ([\d,]+) (\w+) Augmentations\s*$", RegexOptions.Compiled | RegexOptions.Multiline);
        private static readonly Regex TinkeredRegex =new Regex(@"\(([+-]\d+) tinkered\)", RegexOptions.Compiled);
        private static readonly Regex BandRegex = new Regex(@"\[(\d+)-(\d+)\]", RegexOptions.Compiled);
        private static readonly Regex ValueRegex = new Regex(@"^\+?(\d+)", RegexOptions.Compiled);
        private static readonly LootModifier[] GearLines = LootProps.GearModifiers.OrderByDescending(m => m.Name.Length).ToArray();

        private sealed class TextLine { public LootModifier Line; public int? Value; public int[] Band; public bool Off; }

        /// <summary>
        /// Reads one item. The loot properties, when the server sends them, are the truth: they give the unlocked values and a
        /// line they leave out is absent, whatever older text says. The one exception is a piece that has the version marker
        /// and no lines at all, the server's own sign of a piece whose block exists only as text.
        /// </summary>
        public static GearPiece Read(int id, string name, int objectClass, bool appraised, IDictionary<int, int> ints, string useText, string description, IEnumerable<int> spells) {
            int Int(int key) => ints != null && ints.TryGetValue(key, out var v) ? v : 0;
            var piece = new GearPiece {
                ObjectId = id, Name = name ?? "", ObjectClass = objectClass,
                EquipableSlots = Int(LootProps.EquipableSlots), EquippedSlots = Int(EquippedSlotsProp), Coverage = Int(LootProps.Coverage),
                Tier = Int(LootProps.GearTier), SetId = Int(SetProp), CloakProc = Int(CloakProcProp),
                Category = GearCategories.Of(objectClass, Int(LootProps.EquipableSlots), Int(LootProps.Coverage)),
            };
            if (!appraised) {
                piece.Format = GearDataFormat.Unappraised;
                piece.Incomplete = "not appraised";
                return piece;
            }
            if (spells != null) piece.Spells.AddRange(spells);
            if (ints != null && ints.ContainsKey(LootProps.PropertiesUsed)) piece.PropertiesUsed = Int(LootProps.PropertiesUsed);
            if (ints != null && ints.ContainsKey(LootProps.PropertiesLimit)) piece.PropertiesLimit = Int(LootProps.PropertiesLimit);
            foreach (var props in GateProps)
                if (Int(props[0]) > 0)
                    piece.Gates.Add(new WieldGate { Type = Int(props[0]), Key = Int(props[1]), Value = Int(props[2]) });

            ReadTextGates(piece, description);

            var bullets = Bullets(useText);
            if (bullets.Count == 0) bullets = Bullets(description);
            bool zoneLocked = bullets.Any(b => b.StartsWith(ZoneLockedLine, StringComparison.Ordinal));
            var lines = ParseLines(bullets, piece);
            int version = Int(LootProps.Version);
            bool hasNumericLines = LootProps.GearModifiers.Any(m => ints != null && ints.ContainsKey(m.ValueId));

            if (version >= 1 && hasNumericLines) {
                piece.Format = GearDataFormat.Numeric;
                ReadNumeric(piece, ints, lines, zoneLocked);
            }
            else if (lines.Count > 0 || zoneLocked) {
                piece.Format = GearDataFormat.Text;
                ReadText(piece, lines, zoneLocked);
                if (version >= 1) piece.Warnings.Add("version marker without numeric lines: read from the text");
            }
            else if (version >= 1) {
                piece.Format = GearDataFormat.Numeric;
                piece.Incomplete = "tier 11+ marker with no lines in either source";
            }
            else {
                piece.Format = GearDataFormat.Retail;
                foreach (var rating in RetailRatings)
                    if (Int(rating.Key) > 0) piece.Stats[rating.Value] = Int(rating.Key);
                piece.HasUnmodeledEffects = piece.Spells.Count > 0 || !string.IsNullOrWhiteSpace(useText);
            }

            return piece;
        }

        // A real T13 ring's properties carry two of its three gates; the third is only in the description. A gate named here that
        // this table doesn't know keeps key 0, which nothing proves, so the comparison says it can't tell.
        public static void ReadTextGates(GearPiece piece, string description) {
            if (string.IsNullOrEmpty(description)) return;
            foreach (Match match in TextGateRegex.Matches(description)) {
                if (!long.TryParse(match.Groups[1].Value.Replace(",", ""), NumberStyles.Integer, CultureInfo.InvariantCulture, out var value)) continue;
                AugGateKeys.TryGetValue(match.Groups[2].Value, out var key);
                if (key != 0 && piece.Gates.Any(g => g.Type == WieldGate.Int64Stat && g.Key == key)) continue;
                piece.Gates.Add(new WieldGate { Type = WieldGate.Int64Stat, Key = key, Value = value });
            }
        }

        private static void ReadNumeric(GearPiece piece,IDictionary<int, int> ints, List<TextLine> lines, bool zoneLocked) {
            foreach (var m in LootProps.GearModifiers) {
                if (!ints.TryGetValue(m.ValueId, out var value) || value == 0) continue;
                if (value < 0) { piece.Unknown.Add(m.Key); piece.Warnings.Add("malformed numeric value for " + m.Name); continue; }
                piece.Stats[m.Key] = value;
            }
            foreach (var line in lines) {
                if (line.Band != null) piece.Bands[line.Line.Key] = line.Band;
                if (!piece.Stats.TryGetValue(line.Line.Key, out var number)) {
                    piece.Warnings.Add("text lists " + line.Line.Name + " but the numeric block does not; treated as absent");
                    continue;
                }
                // under a zone lock the text prints +0, so it can't disagree with anything
                if (!zoneLocked && !line.Off && line.Value.HasValue && line.Value.Value != number)
                    piece.Warnings.Add(line.Line.Name + ": text " + line.Value.Value.ToString(CultureInfo.InvariantCulture) + ", numeric " + number.ToString(CultureInfo.InvariantCulture) + "; numeric used");
            }
        }

        private static void ReadText(GearPiece piece, List<TextLine> lines, bool zoneLocked) {
            if (zoneLocked) piece.Incomplete = "zone lock hides the rolls and the server sent no numbers";
            foreach (var line in lines) {
                var key = line.Line.Key;
                if (line.Band != null) piece.Bands[key] = line.Band;
                bool flag = !line.Line.HasGrade;   // an on/off special prints no number
                if (zoneLocked || line.Off) { piece.Unknown.Add(key); continue; }
                if (!line.Value.HasValue && flag) { piece.Stats[key] = 1; continue; }
                if (!line.Value.HasValue) { piece.Unknown.Add(key); piece.Warnings.Add("no readable value for " + line.Line.Name); continue; }
                if (line.Band != null && line.Value.Value < line.Band[0]) {
                    piece.Unknown.Add(key);
                    piece.Warnings.Add(line.Line.Name + " is below its band; treated as unknown");
                    continue;
                }
                piece.Stats[key] = line.Value.Value;
            }
        }

        private static List<TextLine> ParseLines(List<string> bullets, GearPiece piece) {
            var lines = new List<TextLine>();
            foreach (var bullet in bullets) {
                if (bullet.StartsWith(ZoneLockedLine, StringComparison.Ordinal) || bullet.StartsWith("Gear Grade:", StringComparison.Ordinal)
                    || bullet.StartsWith("Properties:", StringComparison.Ordinal) || bullet.StartsWith("Tainted:", StringComparison.Ordinal))
                    continue;
                var line = GearLines.FirstOrDefault(m => bullet == m.Name || bullet.StartsWith(m.Name + " ", StringComparison.Ordinal));
                if (line == null) {
                    // a T11+ cloak prints its proc here; the rest are lines this build does not know
                    if (piece.Category != GearCategory.Cloak) piece.Warnings.Add("unknown line: " + bullet);
                    continue;
                }
                var result = new TextLine { Line = line, Off = bullet.Contains(OffMarker) };
                var band = BandRegex.Match(bullet);
                if (band.Success)
                    result.Band = new[] { int.Parse(band.Groups[1].Value, CultureInfo.InvariantCulture), int.Parse(band.Groups[2].Value, CultureInfo.InvariantCulture) };
                var value = ValueRegex.Match(bullet.Substring(line.Name.Length).Trim());
                if (value.Success) {
                    int number = int.Parse(value.Groups[1].Value, CultureInfo.InvariantCulture);
                    var tinkered = TinkeredRegex.Match(bullet);
                    if (tinkered.Success) number += int.Parse(tinkered.Groups[1].Value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture);
                    result.Value = number;
                }
                lines.Add(result);
            }
            return lines;
        }

        private static List<string> Bullets(string text) {
            var bullets = new List<string>();
            if (string.IsNullOrEmpty(text)) return bullets;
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

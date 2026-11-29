// Compares a candidate piece with a saved set of worn gear: what the whole outfit gains and loses if the candidate replaces what
// it overlaps. There is no total score, because a score would hide the tradeoffs. Pure: no game calls. It only reports a
// verdict; what to do with one is decided elsewhere.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;

namespace UtilityBelt.Lib.Leaftide {
    public enum GearStatPriority { Ignored, Minor, Secondary, Important }

    public enum GearVerdict {
        /// <summary>Not one of the six managed categories.</summary>
        NotManaged,
        /// <summary>The data is not good enough to judge; never read as worse.</summary>
        InsufficientData,
        /// <summary>A wield requirement fails.</summary>
        CannotUse,
        /// <summary>A loss beyond tolerance, with no gain or fewer main stats gained than lost.</summary>
        Downgrade,
        /// <summary>Nothing clears a threshold, or this is a baseline piece itself.</summary>
        Equal,
        /// <summary>A real gain and a real loss, gaining at least as many main stats as it loses.</summary>
        Sidegrade,
        /// <summary>A Secondary gain with nothing lost: better, but not on a stat that was asked for first.</summary>
        MinorUpgrade,
        /// <summary>Strong on the numbers, but it gives up something the numbers cannot value. For a person to judge.</summary>
        NeedsReview,
        /// <summary>An Important gain or wanted effect, with no loss beyond tolerance.</summary>
        ClearUpgrade,
    }

    public sealed class GearStatRule {
        public GearStatPriority Priority;
        public int MinGain, AllowedLoss;
    }

    public sealed class GearPolicy {
        /// <summary>Raise this when the comparison's meaning changes, so saved baselines and reports show they are older.</summary>
        public const int FormulaVersion = 1;
        /// <summary>Raise this when only the verdict names change: what is compared is the same, so saved baselines stay valid, but reports show the difference.</summary>
        public const int VerdictRulesVersion = 2;
        /// <summary>The server's default worn cap for Life on Hit (lifeonhit_cap).</summary>
        public const int LifeOnHitCapDefault = 25;

        public Dictionary<int, GearStatRule> Stats = new Dictionary<int, GearStatRule>();
        /// <summary>Catalog keys where any gain counts and any loss is a real loss.</summary>
        public HashSet<int> WantedEffects = new HashSet<int>();
        /// <summary>Spell families where losing the last source is a real loss.</summary>
        public HashSet<int> WantedSpellFamilies = new HashSet<int>();
        public int LifeOnHitCap = LifeOnHitCapDefault;

        private static readonly int[] ChaseAndSpecials = { 33, 47, 48, 41, 42, 44, 45, 46 };

        private static GearPolicy Preset(int[] important, int[] secondary) {
            var policy = new GearPolicy { WantedEffects = new HashSet<int>(ChaseAndSpecials) };
            foreach (var m in LootProps.GearModifiers) {
                if (policy.WantedEffects.Contains(m.Key)) continue;
                if (m.Key == 32) { policy.Stats[m.Key] = new GearStatRule { Priority = GearStatPriority.Ignored }; continue; }
                policy.Stats[m.Key] = important.Contains(m.Key) ? new GearStatRule { Priority = GearStatPriority.Important, MinGain = 5, AllowedLoss = 3 }
                    : secondary.Contains(m.Key) ? new GearStatRule { Priority = GearStatPriority.Secondary, MinGain = 10, AllowedLoss = 10 }
                    : new GearStatRule { Priority = GearStatPriority.Minor, MinGain = 10, AllowedLoss = 15 };
            }
            return policy;
        }

        public static GearPolicy Balanced() => Preset(new[] { 28, 19, 43 }, new[] { 29, 50 });
        public static GearPolicy Damage() => Preset(new[] { 28, 29, 43 }, new[] { 19, 50 });
        public static GearPolicy Survival() => Preset(new[] { 19, 50, 43 }, new[] { 28, 51, 52 });

        public GearStatRule Rule(int key) => Stats.TryGetValue(key, out var rule) ? rule : new GearStatRule { Priority = GearStatPriority.Minor, MinGain = 10, AllowedLoss = 15 };
    }

    /// <summary>What the wearer is known to meet, for requirements a worn piece does not already prove.</summary>
    public sealed class GearWearer {
        /// <summary>Returns what the character has for a requirement, or null when that is not known. Zero means not known.</summary>
        public Func<WieldGate, long?> Known = _ => null;
    }

    public sealed class GearSpellInfo { public int Family, Level; public string Name = ""; }

    public sealed class GearChange {
        public int Key;
        public string Name;
        public int Delta;
        public GearStatPriority Priority;
        public bool Wanted;
        public override string ToString() => Name + " " + Delta.ToString("+0;-0;0", CultureInfo.InvariantCulture);
    }

    /// <summary>The result of one possible replacement.</summary>
    public sealed class GearOption {
        public GearVerdict Verdict;
        public string Reason = "";
        /// <summary>The baseline pieces this choice replaces; empty when it fills an empty slot.</summary>
        public List<GearPiece> Replaces = new List<GearPiece>();
        public string SlotName = "";
        public List<GearChange> Gains = new List<GearChange>(), Losses = new List<GearChange>(), Tolerated = new List<GearChange>(), Small = new List<GearChange>();
        public List<string> SpellsLost = new List<string>(), SpellsGained = new List<string>(), SetNotes = new List<string>();
        /// <summary>Coverage bits a replaced piece held that the candidate leaves empty.</summary>
        public int LeavesUncovered;
        public bool FillsEmpty;
    }

    public sealed class GearComparisonResult {
        public GearVerdict Verdict;
        public string Reason = "";
        public GearCategory Category;
        /// <summary>The option the verdict comes from; null when nothing could be compared.</summary>
        public GearOption Best;
        public List<GearOption> Options = new List<GearOption>();
        /// <summary>What crafting might add. Shown apart and never counted in a verdict.</summary>
        public string Potential = "";
        public List<string> Warnings = new List<string>();

        /// <summary>
        /// Lines a player can read: the verdict, then what each possible replacement gains and loses. Rings and bracelets
        /// get one line per side, each with its own verdict, because either side could be the one replaced.
        /// </summary>
        public List<string> ExplainLines() {
            if (Best == null) return new List<string> { Verdict + ": " + Reason };
            if (Options.Count == 1) return new List<string> { Verdict + ": " + Describe(Best) };
            var lines = new List<string> { Verdict.ToString() };
            lines.AddRange(Options.Select(o => o.Verdict + ": " + Describe(o)));
            return lines;
        }

        /// <summary>The same explanation on one line, for a list row or a report field.</summary>
        public string Explain() => string.Join(" | ", ExplainLines());

        private static string Describe(GearOption option) {
            var text = option.FillsEmpty ? "fills " + option.SlotName : "replaces " + string.Join(" + ", option.Replaces.Select(p => p.Name)) + (option.SlotName.Length > 0 ? " (" + option.SlotName + ")" : "");
            if (option.Gains.Count > 0) text += "; gains " + string.Join(", ", option.Gains);
            if (option.Losses.Count > 0) text += "; loses " + string.Join(", ", option.Losses);
            if (option.Tolerated.Count > 0) text += "; within tolerance " + string.Join(", ", option.Tolerated);
            if (option.SpellsLost.Count > 0) text += "; spells lost " + string.Join(", ", option.SpellsLost);
            if (option.SetNotes.Count > 0) text += "; " + string.Join(", ", option.SetNotes);
            return text;
        }
    }

    public static class GearComparison {
        private const int LeftWrist = 0x10000, RightWrist = 0x20000, LeftFinger = 0x40000, RightFinger = 0x80000;
        private const int LifeOnHitKey = 48;
        // The slot specials: the highest worn piece wins and two never stack (server Creature.GetZoneModifierMax).
        private static readonly HashSet<int> MaxWins = new HashSet<int> { 41, 42, 44, 45, 46 };

        public static GearComparisonResult Compare(GearPiece candidate, IList<GearPiece> baseline, GearPolicy policy, GearWearer wearer = null, Func<int, GearSpellInfo> spellInfo = null) {
            var result = new GearComparisonResult { Category = candidate.Category, Potential = Potential(candidate) };
            result.Warnings.AddRange(candidate.Warnings);
            switch (candidate.Category) {
                case GearCategory.None:
                case GearCategory.Shield:
                case GearCategory.Cloak:
                    return Finish(result, GearVerdict.NotManaged, "not a managed category");
            }
            if (baseline.Any(p => p.ObjectId == candidate.ObjectId && candidate.ObjectId != 0))
                return Finish(result, GearVerdict.Equal, "this is a baseline piece");
            if (candidate.Incomplete != null)
                return Finish(result, GearVerdict.InsufficientData, candidate.Incomplete);
            var unknown = candidate.Unknown.Where(k => Matters(k, policy)).ToList();
            if (unknown.Count > 0)
                return Finish(result, GearVerdict.InsufficientData, "cannot read " + string.Join(", ", unknown.Select(KeyName)));

            var gate = CheckGates(candidate, baseline, wearer ?? new GearWearer());
            if (gate != null) return Finish(result, gate.Value.Verdict, gate.Value.Reason);

            var choices = Choices(candidate, baseline);
            if (choices == null)
                return Finish(result, GearVerdict.InsufficientData, "no coverage or slot to compare");
            foreach (var choice in choices)
                result.Options.Add(Evaluate(candidate, baseline, choice.Replaces, choice.Name, policy, spellInfo));
            result.Best = result.Options.OrderByDescending(o => (int)o.Verdict)
                .ThenBy(o => o.Losses.Count(c => c.Priority == GearStatPriority.Important || c.Wanted))
                .ThenBy(o => o.Losses.Count)
                .ThenBy(o => o.Losses.Concat(o.Tolerated).Count(c => c.Priority == GearStatPriority.Important || c.Wanted))
                .ThenByDescending(o => o.Gains.Count(c => c.Priority == GearStatPriority.Important || c.Wanted))
                .ThenByDescending(o => o.Gains.Where(c => c.Priority == GearStatPriority.Important).Sum(c => c.Delta))
                .First();
            result.Verdict = result.Best.Verdict;
            result.Reason = result.Best.Reason;
            return result;
        }

        private static GearComparisonResult Finish(GearComparisonResult result, GearVerdict verdict, string reason) {
            result.Verdict = verdict;
            result.Reason = reason;
            return result;
        }

        private static bool Matters(int key, GearPolicy policy) => policy.WantedEffects.Contains(key) || policy.Rule(key).Priority != GearStatPriority.Ignored;
        private static string KeyName(int key) => LootProps.Modifier(key)?.Name ?? key.ToString(CultureInfo.InvariantCulture);

        private static string Potential(GearPiece piece) {
            if (piece.PropertiesUsed < 0 || piece.PropertiesLimit <= piece.PropertiesUsed) return "";
            return (piece.PropertiesLimit - piece.PropertiesUsed).ToString(CultureInfo.InvariantCulture) + " open property slot(s); not counted";
        }

        /// <summary>
        /// A worn piece proves its own gates, since it could not be worn without them. Other gates need a known value; zero is not
        /// a known value, because UB's counts read zero until they have been refreshed.
        /// </summary>
        private static (GearVerdict Verdict, string Reason)? CheckGates(GearPiece candidate, IList<GearPiece> baseline, GearWearer wearer) {
            string unknown = null;
            foreach (var gate in candidate.Gates) {
                // only requirements that are a minimum: a heritage or creature type gate has to match exactly
                bool minimum = gate.Type >= 1 && gate.Type <= 8 || gate.Type == WieldGate.Int64Stat;
                bool unknownName = gate.Type == WieldGate.Int64Stat && gate.Key == 0;
                bool proven = minimum && !unknownName && baseline.SelectMany(p => p.Gates).Any(g => g.Type == gate.Type && g.Key == gate.Key && g.Value >= gate.Value);
                if (proven) continue;
                var known = wearer.Known(gate);
                if (known.HasValue && known.Value > 0) {
                    if (known.Value < gate.Value)
                        return (GearVerdict.CannotUse, "needs " + gate.Value.ToString(CultureInfo.InvariantCulture) + " of requirement " + gate.Key.ToString(CultureInfo.InvariantCulture) + ", has " + known.Value.ToString(CultureInfo.InvariantCulture));
                    continue;
                }
                unknown = unknown ?? "cannot tell whether requirement " + gate.Key.ToString(CultureInfo.InvariantCulture) + " (" + gate.Value.ToString(CultureInfo.InvariantCulture) + ") is met";
            }
            return unknown == null ? ((GearVerdict, string)?)null : (GearVerdict.InsufficientData, unknown);
        }

        private sealed class Choice { public string Name = ""; public List<GearPiece> Replaces = new List<GearPiece>(); }

        /// <summary>The replacements open to the candidate; null when it has nothing to compare by.</summary>
        private static List<Choice> Choices(GearPiece candidate, IList<GearPiece> baseline) {
            switch (candidate.Category) {
                case GearCategory.Ring: return Pair(baseline, "left ring", LeftFinger, "right ring", RightFinger);
                case GearCategory.Bracelet: return Pair(baseline, "left bracelet", LeftWrist, "right bracelet", RightWrist);
                case GearCategory.Necklace:
                case GearCategory.Trinket:
                    var name = candidate.Category == GearCategory.Necklace ? "necklace" : "trinket";
                    return new List<Choice> { new Choice { Name = name, Replaces = baseline.Where(p => (p.EquippedSlots & candidate.EquipableSlots) != 0).ToList() } };
            }
            if (candidate.Coverage == 0) return null;
            // Armor and clothing clash by coverage, not equip mask: a doublet (0x6) and pants (0xC4) are worn together.
            return new List<Choice> { new Choice { Name = "coverage", Replaces = baseline.Where(p => (p.ObjectClass == 2 || p.ObjectClass == 3) && p.Category != GearCategory.Cloak && (p.Coverage & candidate.Coverage) != 0).ToList() } };
        }

        private static List<Choice> Pair(IList<GearPiece> baseline, string firstName, int first, string secondName, int second) {
            return new List<Choice> {
                new Choice { Name = firstName, Replaces = baseline.Where(p => (p.EquippedSlots & first) != 0).ToList() },
                new Choice { Name = secondName, Replaces = baseline.Where(p => (p.EquippedSlots & second) != 0).ToList() },
            };
        }

        private static GearOption Evaluate(GearPiece candidate, IList<GearPiece> baseline, List<GearPiece> replaces, string name, GearPolicy policy, Func<int, GearSpellInfo> spellInfo) {
            var option = new GearOption { Replaces = replaces, SlotName = name == "coverage" ? "" : name, FillsEmpty = replaces.Count == 0 };
            if (option.FillsEmpty && name == "coverage") option.SlotName = "an empty slot";

            var broken = replaces.FirstOrDefault(p => p.Incomplete != null);
            if (broken != null) return Set(option, GearVerdict.InsufficientData, "baseline piece " + broken.Name + ": " + broken.Incomplete);
            var hidden = replaces.SelectMany(p => p.Unknown).FirstOrDefault(k => Matters(k, policy));
            if (hidden != 0) return Set(option, GearVerdict.InsufficientData, "baseline value unknown: " + KeyName(hidden));

            var after = baseline.Except(replaces).Concat(new[] { candidate }).ToList();
            foreach (var key in baseline.SelectMany(p => p.Stats.Keys).Concat(candidate.Stats.Keys).Distinct().OrderBy(k => k)) {
                int delta = Total(after, key, policy) - Total(baseline, key, policy);
                bool wanted = policy.WantedEffects.Contains(key);
                var rule = policy.Rule(key);
                if (delta == 0 || (!wanted && rule.Priority == GearStatPriority.Ignored)) continue;
                var change = new GearChange { Key = key, Name = KeyName(key), Delta = delta, Priority = rule.Priority, Wanted = wanted };
                if (delta > 0) {
                    if (wanted || delta >= rule.MinGain) option.Gains.Add(change);
                    else option.Small.Add(change);
                }
                else if (wanted || -delta > rule.AllowedLoss) option.Losses.Add(change);
                else option.Tolerated.Add(change);
            }

            CompareSpells(candidate, baseline, replaces, after, policy, spellInfo, option);
            CompareSets(candidate, baseline, after, option);
            option.LeavesUncovered = replaces.Aggregate(0, (bits, p) => bits | p.Coverage) & ~candidate.Coverage;

            return Decide(option, replaces);
        }

        private static int Total(IEnumerable<GearPiece> pieces, int key, GearPolicy policy) {
            if (MaxWins.Contains(key)) return pieces.Select(p => p.Stat(key)).DefaultIfEmpty(0).Max();
            int sum = pieces.Sum(p => p.Stat(key));
            return key == LifeOnHitKey ? Math.Min(sum, policy.LifeOnHitCap) : sum;
        }

        /// <summary>A spell only counts as lost when nothing left in the outfit gives its family at the same level or better.</summary>
        private static void CompareSpells(GearPiece candidate, IList<GearPiece> baseline, List<GearPiece> replaces, List<GearPiece> after, GearPolicy policy, Func<int, GearSpellInfo> spellInfo, GearOption option) {
            GearSpellInfo Info(int id) => spellInfo?.Invoke(id) ?? new GearSpellInfo { Family = -id, Level = 0, Name = "spell " + id.ToString(CultureInfo.InvariantCulture) };
            foreach (var spell in replaces.SelectMany(p => p.Spells).Distinct()) {
                var info = Info(spell);
                if (after.SelectMany(p => p.Spells).Select(Info).Any(s => s.Family == info.Family && s.Level >= info.Level)) continue;
                option.SpellsLost.Add(info.Name);
                if (policy.WantedSpellFamilies.Contains(info.Family))
                    option.Losses.Add(new GearChange { Key = 0, Name = info.Name, Delta = -1, Priority = GearStatPriority.Important, Wanted = true });
            }
            foreach (var spell in candidate.Spells.Distinct()) {
                var info = Info(spell);
                if (baseline.SelectMany(p => p.Spells).Select(Info).Any(s => s.Family == info.Family && s.Level >= info.Level)) continue;
                option.SpellsGained.Add(info.Name);
                if (policy.WantedSpellFamilies.Contains(info.Family))
                    option.Gains.Add(new GearChange { Key = 0, Name = info.Name, Delta = 1, Priority = GearStatPriority.Important, Wanted = true });
            }
        }

        private static void CompareSets(GearPiece candidate, IList<GearPiece> baseline, List<GearPiece> after, GearOption option) {
            foreach (var set in baseline.Concat(new[] { candidate }).Where(p => p.SetId > 0).Select(p => p.SetId).Distinct()) {
                int before = baseline.Count(p => p.SetId == set), now = after.Count(p => p.SetId == set);
                if (before == now || (before < 2 && now < 2)) continue;
                option.SetNotes.Add("set " + set.ToString(CultureInfo.InvariantCulture) + " " + before.ToString(CultureInfo.InvariantCulture) + " to " + now.ToString(CultureInfo.InvariantCulture) + " pieces");
            }
        }

        private static GearOption Decide(GearOption option, List<GearPiece> replaces) {
            bool credited = option.Gains.Any(c => c.Wanted || c.Priority == GearStatPriority.Important);
            bool secondary = option.Gains.Any(c => c.Priority == GearStatPriority.Secondary);
            bool anyGain = credited || secondary;
            bool lost = option.Losses.Count > 0;
            bool lostImportant = option.Losses.Any(c => c.Priority == GearStatPriority.Important);

            if (option.FillsEmpty)
                return credited ? Set(option, GearVerdict.ClearUpgrade, "fills an empty slot") : Set(option, GearVerdict.Equal, "fills an empty slot but has no line that was asked for");
            // Good on the stats that matter, over something the numbers cannot value: that goes to a person.
            var unmodeled = replaces.FirstOrDefault(p => p.HasUnmodeledEffects);
            if (unmodeled != null && anyGain && !lostImportant)
                return Set(option, GearVerdict.NeedsReview, unmodeled.Name + " has spells or effects this comparison cannot value");
            // Main means Important or wanted under the preset. Counted line by line, never added up: a Secondary gain alone does not make up for a main stat lost.
            if (lost && anyGain) {
                int gainedMain = option.Gains.Count(c => c.Wanted || c.Priority == GearStatPriority.Important);
                int lostMain = option.Losses.Count(c => c.Wanted || c.Priority == GearStatPriority.Important);
                return gainedMain >= lostMain ? Set(option, GearVerdict.Sidegrade, "gains and losses on stats that matter")
                    : Set(option, GearVerdict.Downgrade, "gives up more main stats than it gains");
            }
            if (lost)
                return Set(option, GearVerdict.Downgrade, "no gain that outweighs the losses");
            if (!anyGain)
                return Set(option, GearVerdict.Equal, "nothing clears a threshold");

            if (option.SetNotes.Count > 0 && replaces.Any(p => p.SetId > 0))
                return Set(option, GearVerdict.NeedsReview, "changes a set whose bonus this comparison cannot value");

            return credited ? Set(option, GearVerdict.ClearUpgrade, "better on stats that matter, with no loss beyond tolerance")
                : Set(option, GearVerdict.MinorUpgrade, "better on a Secondary stat only, with nothing lost");
        }

        private static GearOption Set(GearOption option, GearVerdict verdict, string reason) {
            option.Verdict = verdict;
            option.Reason = reason;
            return option;
        }
    }
}

using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using UtilityBelt.Lib.Leaftide;
namespace UBManager {
    internal static class GearCheck {
        private static int Integer(object value) => unchecked((int)Convert.ToInt64(value, CultureInfo.InvariantCulture));
        private static GearPiece Piece(Dictionary<string,object> row) {
            var raw = Json.GetObject(row,"int_properties") ?? throw new InvalidDataException("Missing appraisal integers.");
            var ints = raw.ToDictionary(p=>int.Parse(p.Key,CultureInfo.InvariantCulture),p=>Integer(p.Value));
            if (row.TryGetValue("equipped_slot",out var worn)) ints[10]=Integer(worn);
            var spells = (row.TryGetValue("spell_ids",out var ids) ? ids as IEnumerable : null);
            return GearReader.Read(Integer(row["id"]),Json.Get(row,"name"),Integer(row["object_class"]),Convert.ToBoolean(row["identified"]),ints,Json.Get(row,"use"),Json.Get(row,"description"),spells?.Cast<object>().Select(Integer) ?? Enumerable.Empty<int>());
        }
        public static IEnumerable<string> Compare(string baselinePath,string itemPath,string preset) {
            var baseline=Json.ReadObjectFile(baselinePath);
            var pieces=((IEnumerable)baseline["pieces"]).Cast<Dictionary<string,object>>().Select(Piece).ToList();
            GearPolicy policy;
            switch((preset ?? "balanced").ToLowerInvariant()) {
                case "balanced": policy=GearPolicy.Balanced(); break;
                case "damage": policy=GearPolicy.Damage(); break;
                case "survival": policy=GearPolicy.Survival(); break;
                default: throw new ArgumentException("Supported presets are balanced, damage and survival.");
            }
            var result=GearComparison.Compare(Piece(Json.ReadObjectFile(itemPath)),pieces,policy);
            return result.ExplainLines().Concat(result.Warnings).ToArray();
        }
    }
}

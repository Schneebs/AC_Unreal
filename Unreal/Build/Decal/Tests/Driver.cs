using System.Linq;
using System;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;

// Exercise the shipped executable with test bytes without adding a command
// line switch to load test data in production.
class Driver
{
    sealed class ProbeReader : TextReader
    {
        readonly Assembly host;
        readonly System.Collections.Generic.Queue<string> pending=new System.Collections.Generic.Queue<string>();
        object toolbarView;
        object activeView;
        void GameAction(Control widget,string action,Control descendant=null)
        {
            var view=activeView??toolbarView;
            var type=view.GetType();
            // Original Mag-Tools uses unnamed notebooks. Walk up from its named filter list
            // to find the same control ID Slate receives in the published view.
            var wrapper=type.GetProperty("Item").GetValue(view,new object[]{(descendant??widget).Name});
            var baseType=wrapper.GetType();
            while(baseType.Name!="HudControl")baseType=baseType.BaseType;
            var fields=BindingFlags.NonPublic|BindingFlags.Instance;
            while(wrapper!=null && baseType.GetField("Widget",fields).GetValue(wrapper)!=widget)
                wrapper=baseType.GetField("Parent",fields).GetValue(wrapper);
            if(wrapper==null)throw new Exception("No published control for "+widget.GetType().Name+" "+widget.Name);
            int id=(int)baseType.GetField("ViewControlId",BindingFlags.NonPublic|BindingFlags.Instance).GetValue(wrapper);
            pending.Enqueue("INPUT\t"+type.GetProperty("ToolbarId").GetValue(view,null)+"\t"+id+"\t"+action);
            pending.Enqueue("VIEWS");
        }

        Form activeForm;
        public ProbeReader(Assembly assembly) {host=assembly;}
        public override string ReadLine()
        {
            if(pending.Count!=0)return pending.Dequeue();
            string line;
            while((line=Console.ReadLine())!=null)
            {
                if(MagProbe.Run(line,host))continue;
                if(line=="CHECKHUDREPAINT")
                {
                    var type=host.GetType("Decal.Adapter.Wrappers.Hud");
                    const BindingFlags hidden=BindingFlags.NonPublic;
                    var active=(System.Collections.IDictionary)type.GetField("Active",hidden|BindingFlags.Static).GetValue(null);
                    object hud=active.Values.Cast<object>().First();
                    var hudFrame=type.GetMethod("Frame",hidden|BindingFlags.Instance);
                    var first=hudFrame.Invoke(hud,new object[]{true});
                    type.GetMethod("EndRender").Invoke(hud,null);
                    if(first==null || hudFrame.Invoke(hud,new object[]{false})!=null)
                        throw new Exception("Identical GoArrow repaint produced a second frame.");
                    var revealed=hudFrame.Invoke(hud,new object[]{true});
                    var pixels=first.GetType().GetProperty("pixels");
                    if(!Object.Equals(pixels.GetValue(first,null),pixels.GetValue(revealed,null)))
                        throw new Exception("Reopening a HUD lost its pixels.");
                    Console.WriteLine("Verified GoArrow repeated redraw and reveal");
                    continue;
                }
                if(line.StartsWith("CHECKTANKDB\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var db=services.GetType().GetField("y",all).GetValue(services);
                    var type=db.GetType();
                    var tables=(System.Collections.IDictionary)type.GetField("c",all).GetValue(db);
                    if(!(bool)type.GetMethod("f",all,null,Type.EmptyTypes,null).Invoke(db,null) ||
                        !tables.Contains("SpeciesMembers") || !tables.Contains("AmmunitionOptions"))
                        throw new Exception("Original vTank GameInfoDB is not ready for gameplay.");
                    if(Offline.VersionRequests!=0 || Offline.DatabaseRequests!=int.Parse(line.Split('\t')[1]))
                        throw new Exception("Unexpected vTank update requests: version="+Offline.VersionRequests+" db="+Offline.DatabaseRequests);
                    Console.WriteLine("Verified "+line);
                    continue;
                }
                if(line=="CHECKFELLOWS")
                {
                    var dll=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="OracleOfDereth");
                    var party=dll.GetType("OracleOfDereth.Fellowship",true);
                    const BindingFlags query=BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    Func<string,object> read=key=>party.GetMethod(key,query,null,Type.EmptyTypes,null).Invoke(null,null);
                    var members=(System.Collections.Generic.Dictionary<int,string>)read("Fellows");
                    if((string)read("Name")!="Example" || (uint)read("LeaderId")!=43 || (string)read("LeaderName")!="Alice" ||
                        (int)read("FellowCount")!=2 || members[44]!="Bob" || !(bool)read("IsInFellowship") ||
                        !(bool)read("IsOpen") || !(bool)read("IsShareXp") || (bool)read("IsEvenXPSplit") ||
                        (int)dll.GetType("OracleOfDereth.Util",true).GetMethod("CurrentLandblockId",query).Invoke(null,null)!=2095644713)
                        throw new Exception("Wrong fellowship or landcell");
                    Console.WriteLine("FELLOWS verified");
                    continue;
                }
                if(line=="CHECKTARGETELEMENT")
                {
                    var dll=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="TargetHUD");
                    var api=dll.GetType("TargetHUD.VTankIntegration");
                    foreach(string method in new[]{"FindElementVulnerability","FindElementVulnerabilityAuto"})
                    {
                        object[] args=method.EndsWith("Auto")?new object[]{"Mudlurk Mosswart"}:new object[]{78,"Mudlurk Mosswart"};
                        var result=(string)api.GetMethod(method).Invoke(null,args);
                        if(!new[]{"Pierce","Bludgeon","Slash","Acid","Lightning","Cold","Fire"}.Contains(result))
                            throw new Exception(method+" did not return a vTank damage type: "+result);
                    }
                    Console.WriteLine("TargetHUD element queries verified");continue;
                }
                if(line=="CHECKTARGETHUD")
                {
                    const BindingFlags hidden=BindingFlags.Instance|BindingFlags.NonPublic;
                    var manager=host.GetType("Decal.Adapter.CoreManager");
                    var core=manager.GetProperty("Current").GetValue(null,null);
                    var callbacks=(Delegate)manager.GetField("PluginInitComplete",hidden).GetValue(core);
                    var plugin=callbacks.GetInvocationList().Select(d=>d.Target).First(o=>o!=null&&o.GetType().FullName=="TargetHUD.PluginCore");
                    var db=plugin.GetType().GetField("DebuffDB").GetValue(plugin);
                    var effects=(System.Collections.ICollection)db.GetType().GetProperty("DebuffEffects").GetValue(db,null);
                    var cache=plugin.GetType().GetField("TargetCache").GetValue(plugin);
                    var hud=plugin.GetType().GetField("TargetHud",hidden).GetValue(plugin);
                    if(effects.Count==0||cache.GetType().GetMethod("GetTarget").Invoke(cache,new object[]{78})==null||
                        !(bool)hud.GetType().GetProperty("Visible").GetValue(hud,null))throw new Exception("TargetHUD did not load effects and show the selected target.");
                    Console.WriteLine("Verified TargetHUD monster selection and debuff database");continue;
                }
                if(line.StartsWith("CHECKACPLUS\t"))
                {
                    var expected=line.Split('\t');
                    var assembly=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="ACPlus");
                    var type=assembly.GetType("ACPlus.PluginCore",true);
                    var plugin=type.GetProperty("Current").GetValue(null,null);
                    var options=type.GetProperty("OptionsWindow",BindingFlags.Instance|BindingFlags.NonPublic).GetValue(plugin,null);
                    var tracker=type.GetProperty("Item").GetValue(plugin,new object[]{"Experience Tracker"});
                    if((bool)options.GetType().GetProperty("Visible").GetValue(options,null)!=(expected[1]=="open") ||
                        (int)tracker.GetType().GetProperty("TotalXP").GetValue(tracker,null)!=int.Parse(expected[2]))
                        throw new Exception("Incorrect original AC+ options window or session XP.");
                    Console.WriteLine("Verified AC+ "+expected[1]+" with "+expected[2]+" earned XP");
                    continue;
                }
                if(line=="CHECKTREESTATS")
                {
                    var plugin=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="TreeStats");
                    var character=plugin.GetType("TreeStats.Character",true);
                    character.GetMethod("GetCharacterInfo",BindingFlags.NonPublic|BindingFlags.Static).Invoke(null,null);
                    if(string.IsNullOrEmpty((string)character.GetField("lastMessage").GetValue(null)))
                        throw new Exception("TreeStats failed to serialize the character.");
                    var log=(string)plugin.GetType("TreeStats.Logging").GetProperty("messagesFile").GetValue(null,null);
                    var report=Array.FindLast(File.ReadAllLines(log),entry=>entry.Contains("] {\""));
                    if(report==null)throw new Exception("Missing offline TreeStats report.");
                    Console.WriteLine("TREESTATS\t"+report.Substring(report.IndexOf("] {",StringComparison.Ordinal)+2));
                    continue;
                }
                if(line=="CHECKVGIDATA")
                {
                    var assembly=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="VirindiGlobalInventory");
                    var type=assembly.GetType("i",true);
                    var data=Activator.CreateInstance(type,true);
                    type.GetMethod("a",BindingFlags.Instance|BindingFlags.Public,null,Type.EmptyTypes,null).Invoke(data,null);
                    var attributes=(System.Collections.IDictionary)type.GetField("c").GetValue(data);
                    var strength=attributes[(uint)1];
                    var stats=strength.GetType();
                    if(attributes.Count!=6||(int)stats.GetField("a").GetValue(strength)!=200 ||
                        (int)stats.GetField("b").GetValue(strength)!=250 || (int)stats.GetField("c").GetValue(strength)!=100 ||
                        (int)stats.GetField("d").GetValue(strength)!=12345)throw new Exception("GlobalInventory lost attribute data.");
                    var skills=(System.Collections.IDictionary)type.GetField("v").GetValue(data);
                    var life=skills[(uint)33];var skill=life.GetType();
                    if(skills.Count<40||(int)skill.GetField("a").GetValue(life)!=300||(int)skill.GetField("e").GetValue(life)!=54321)
                        throw new Exception("GlobalInventory lost skill data or skill enumeration.");
                    if((long)type.GetField("z").GetValue(data)!=5000000000L || (int)type.GetField("f").GetValue(data)!=84 ||
                        (int)type.GetField("g").GetValue(data)!=25200 || (string)type.GetField("l").GetValue(data)!="Male")
                        throw new Exception("GlobalInventory lost character details.");
                    Console.WriteLine("VGI original character snapshot verified");
                    continue;
                }
                if(line=="CHECKDUNGEONS")
                {
                    const BindingFlags fields=BindingFlags.Instance|BindingFlags.NonPublic;
                    var manager=host.GetType("Decal.Adapter.CoreManager");
                    var core=manager.GetProperty("Current").GetValue(null,null);
                    var callbacks=(Delegate)manager.GetField("PluginInitComplete",fields).GetValue(core);
                    object plugin=null;
                    foreach(var callback in callbacks.GetInvocationList())
                        if(callback.Target!=null&&callback.Target.GetType().FullName=="GoArrow.PluginCore")plugin=callback.Target;
                    if(plugin==null)throw new Exception("Missing original GoArrow instance.");
                    var hud=plugin.GetType().GetField("mDungeonHud",fields).GetValue(plugin);
                    var type=hud.GetType();
                    Func<bool> loaded=delegate{return (bool)type.GetProperty("IsDungeonListLoaded").GetValue(hud,null);};
                    for(int i=0;i<100&&!loaded();i++){System.Threading.Thread.Sleep(20);Application.DoEvents();}
                    if(!loaded())throw new Exception("Original GoArrow did not parse the restored dungeon index.");
                    string index=(string)type.GetField("mDungeonListPath",fields).GetValue(hud);
                    File.SetLastWriteTime(index,new DateTime(2001,1,1));
                    type.GetMethod("LoadDungeonListFile",fields).Invoke(hud,new object[]{1});
                    if(!loaded())throw new Exception("Working old dungeon index expired.");
                    type.GetProperty("Visible").SetValue(hud,true,null);
                    type.GetMethod("LoadDungeonById").Invoke(hud,new object[]{1});
                    for(int i=0;i<100&&(int)type.GetProperty("CurrentDungeon").GetValue(hud,null)!=1;i++)
                    {System.Threading.Thread.Sleep(20);Application.DoEvents();}
                    if((int)type.GetProperty("CurrentDungeon").GetValue(hud,null)!=1)
                        throw new Exception("Original GoArrow did not download and display dungeon 0001.");
                    string map=Path.Combine(Path.GetDirectoryName(index),"0001.gif");
                    var bitmap=type.GetField("mMap",fields);
                    ((IDisposable)bitmap.GetValue(hud)).Dispose();
                    bitmap.SetValue(hud,null);
                    File.SetLastWriteTime(map,new DateTime(2001,1,1));
                    if(!(bool)type.GetMethod("LoadMapFromFile",fields).Invoke(hud,new object[]{1,21}))
                        throw new Exception("Working old dungeon map expired.");
                    Console.WriteLine("DUNGEONS verified original async index/map completion and aged cache reuse");
                    continue;
                }
                if(line=="VERIFYDAT")
                {
                    var manager=host.GetType("Decal.Adapter.CoreManager");
                    var core=manager.GetProperty("Current").GetValue(null,null);
                    var files=manager.GetProperty("FileService").GetValue(core,null);
                    Func<string,int,object> lookup=delegate(string name,int id){
                        var table=files.GetType().GetProperty(name).GetValue(files,null);
                        return table.GetType().GetMethod("GetById").Invoke(table,new object[]{id});
                    };
                    var material=lookup("MaterialTable",16);
                    var species=lookup("SpeciesTable",3);
                    var skill=lookup("SkillTable",34);
                    if(material==null || (string)material.GetType().GetProperty("Name").GetValue(material,null)!="Black Opal" ||
                        species==null || (string)species.GetType().GetProperty("Name").GetValue(species,null)!="Drudge" ||
                        skill==null || (int)skill.GetType().GetProperty("CreditsToTrain").GetValue(skill,null)<=0 ||
                        (int)skill.GetType().GetProperty("AttributeDivisor").GetValue(skill,null)<=0)
                        throw new Exception("The Decal FileService lost retail material, species or skill data.");
                    Console.WriteLine("Verified retail material, species and skill lookup");
                    continue;
                }
                if(line.StartsWith("CHECKPALETTE\t") || line.StartsWith("CHECKMAPPING\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var args=line.Split('\t');
                    if(args[0]=="CHECKMAPPING")
                    {
                        int mapped=(int)tank.GetType("bu").GetMethod("a",all,null,new[]{typeof(string)},null).Invoke(null,new object[]{args[1]});
                        if(mapped!=int.Parse(args[2]))throw new Exception("Original steering retained the wrong key for "+args[1]);
                    }
                    else
                    {
                        int id=int.Parse(args[1])&0xffffff;
                        byte[] expected=Convert.FromBase64String(args[2]);
                        var actual=(byte[])tank.GetType("hh").GetMethod("a",all,null,new[]{typeof(int)},null).Invoke(null,new object[]{id});
                        if(actual==null || Convert.ToBase64String(actual)!=args[2])throw new Exception("Original palette reader lost retail DAT bytes.");
                        var type=tank.GetType("bb");
                        var sample=Activator.CreateInstance(type);
                        type.GetField("a").SetValue(sample,id);
                        type.GetField("c").SetValue(sample,(byte)1);
                        var color=(System.Drawing.Color)type.GetMethod("a",all,null,Type.EmptyTypes,null).Invoke(sample,null);
                        if(color.ToArgb()!=BitConverter.ToInt32(expected,24))throw new Exception("Original palette matcher returned a different color.");
                    }
                    Console.WriteLine("Verified "+args[0]+" "+args[1]);continue;
                }
                if(line.StartsWith("CHECKFELLOW\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var args=line.Split('\t');
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var tracker=services.GetType().GetField("l",all).GetValue(services);
                    var type=tracker.GetType();
                    var members=type.GetField("l",all).GetValue(tracker);
                    bool present=(bool)members.GetType().GetMethod("ContainsKey").Invoke(members,new object[]{44});
                    if(!(bool)type.GetField("j",all).GetValue(tracker) || (bool)type.GetField("a",all).GetValue(tracker)!=(args[1]=="1") ||
                        present!=(args[2]!="absent"))throw new Exception("Original vTank missed fellowship or panel state");
                    if(present)
                    {
                        var fellow=members.GetType().GetProperty("Item").GetValue(members,new object[]{44});
                        if((int)fellow.GetType().GetField("e").GetValue(fellow)!=int.Parse(args[2]))
                            throw new Exception("Original vTank missed the fellow's current health");
                    }
                    Console.WriteLine("Verified "+line);continue;
                }
                if(line.StartsWith("CHECKPROPERTYMAP\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var args=line.Split('\t');
                    var data=host.GetType("MessageWire").GetMethod("ReadType",all).Invoke(null,new object[]{"CharacterPropertyData",Convert.FromBase64String(args[1])});
                    var type=data.GetType();
                    var get=type.GetProperty("Item",new[]{typeof(string)});
                    var table=get.GetValue(data,new object[]{args[3]});
                    var row=type.GetMethod("Struct",new[]{typeof(int)}).Invoke(table,new object[]{0});
                    if(Convert.ToInt32(get.GetValue(data,new object[]{"flags"}))!=int.Parse(args[2]) ||
                        Convert.ToInt32(get.GetValue(row,new object[]{"value"}))!=int.Parse(args[4]) ||
                        Convert.ToBase64String((byte[])type.GetProperty("RawData").GetValue(data,null))!=args[1])
                        throw new Exception("Login resource/link flags or original bytes were lost");
                    Console.WriteLine("Verified login "+args[3]+" translation");continue;
                }
                if(line.StartsWith("HUNTGEAR\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var args=line.Split('\t');
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var gear=services.GetType().GetField("ax",all).GetValue(services);
                    int held=(int)gear.GetType().GetMethod("g",all,null,Type.EmptyTypes,null).Invoke(gear,null);
                    if(held!=int.Parse(args[1]))throw new Exception("vTank reports equipped weapon "+held+", expected "+args[1]);
                    var controller=services.GetType().GetField("o",all).GetValue(services);
                    var mode=host.GetType("Decal.Adapter.Wrappers.CombatState");
                    var prepare=controller.GetType().GetMethod("a",all,null,new[]{mode,typeof(int),typeof(bool)},null);
                    bool ready=(bool)prepare.Invoke(controller,new object[]{Enum.ToObject(mode,8),52,false});
                    if(ready!=(args[2]=="ready"))throw new Exception("Unexpected vTank combat readiness with weapon "+held);
                    if(ready)tank.GetType("f9").GetMethod("b",all,null,new[]{typeof(int),typeof(int)},null)
                        .Invoke(null,new object[]{27,75}); // Flame Bolt I on the approaching monster
                    continue;
                }
                if(line.StartsWith("CHATWAYPOINT\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Static;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var navigation=services.GetType().GetField("m",all).GetValue(services);
                    var route=navigation.GetType().GetField("k",all).GetValue(navigation);
                    var points=(System.Collections.IList)route.GetType().GetField("b",all).GetValue(route);
                    if(points.Count==0||points[0].GetType()!=tank.GetType("e"))throw new Exception("Original meta did not load its chat waypoint.");
                    var waypoint=points[0];
                    string command=(string)waypoint.GetType().GetField("a",all).GetValue(waypoint);
                    if(command!=line.Split('\t')[1])throw new Exception("Unexpected command in the loaded route: ["+command+"].");
                    waypoint.GetType().GetMethod("f",all,null,Type.EmptyTypes,null).Invoke(waypoint,null);
                    continue;
                }
                if(line.StartsWith("ROUTECOMMAND\t"))
                {
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var routeCommand=tank.GetType("f9").GetMethod("j",BindingFlags.Static|BindingFlags.NonPublic|BindingFlags.Public,
                        null,new[]{typeof(string)},null);
                    routeCommand.Invoke(null,new object[]{line.Substring("ROUTECOMMAND\t".Length)});
                    continue;
                }
                if(line=="HUNTHANDS")
                {
                    const BindingFlags all=BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var equip=tank.GetType("f9").GetMethod("a",all,null,new[]{typeof(int),typeof(bool),typeof(int)},null);
                    equip.Invoke(null,new object[]{80,true,0});
                    equip.Invoke(null,new object[]{81,true,1});
                    var wm=host.GetType("Decal.Adapter.CoreManager");
                    var hooks=wm.GetProperty("Actions").GetValue(wm.GetProperty("Current").GetValue(null,null),null);
                    var h=hooks.GetType();
                    h.GetMethod("UseItem",new[]{typeof(int),typeof(int)}).Invoke(hooks,new object[]{52,1});
                    h.GetMethod("UseItem",new[]{typeof(int),typeof(int),typeof(int)}).Invoke(hooks,new object[]{52,1,43});
                    continue;
                }
                if(line.StartsWith("ITEMHEADER\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var tracker=services.GetType().GetField("q",all).GetValue(services);
                    var objects=(System.Collections.IDictionary)tracker.GetType().GetField("o",all).GetValue(tracker);
                    var item=objects[int.Parse(line.Split('\t')[1])];
                    var ints=(System.Collections.Generic.Dictionary<int,int>)item.GetType().GetField("a",all).GetValue(item);
                    var names=(System.Collections.Generic.Dictionary<int,string>)item.GetType().GetField("b",all).GetValue(item);
                    var doubles=(System.Collections.Generic.Dictionary<int,double>)item.GetType().GetField("d",all).GetValue(item);
                    if(ints[218103843]!=655368||ints[218103826]!=16||ints[218103825]!=4||ints[218103821]!=512||
                        ints[92]!=3||ints[91]!=10||ints[5]!=unchecked((short)33426)||names[184549376]!="Test Launchers"||doubles[167772168]!=2.5||doubles[167772169]!=7.25)
                        throw new Exception("Wrong item properties in original vTank inventory");
                    Console.WriteLine("Original vTank item headers verified");
                    continue;
                }
                if(line.StartsWith("MANASTONES\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var args=line.Split('\t');
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var stones=services.GetType().GetField("ac",all).GetValue(services);
                    if(args[1]=="refill")
                    {
                        var refill=services.GetType().GetField("ab",all).GetValue(services);
                        bool ready=(bool)refill.GetType().GetMethod("d",all,null,Type.EmptyTypes,null).Invoke(refill,null);
                        if(ready!=(args[2]=="use"))throw new Exception("Unexpected vTank worn mana decision for "+line);
                        if(ready)refill.GetType().GetMethod("e",all,null,Type.EmptyTypes,null).Invoke(refill,null);
                        continue;
                    }
                    if(args[1]=="drain")
                    {
                        int donor=int.Parse(args[2]);
                        var core=services.GetType().GetField("ay",all).GetValue(services);
                        var world=core.GetType().GetProperty("WorldFilter").GetValue(core,null);
                        var item=world.GetType().GetProperty("Item").GetValue(world,new object[]{donor});
                        if(!(bool)stones.GetType().GetMethod("b",all,null,new[]{item.GetType()},null).Invoke(stones,new[]{item}))
                            throw new Exception("Original vTank did not recognize the looted mana tank");
                        stones.GetType().GetMethod("b",all,null,new[]{typeof(int)},null).Invoke(stones,new object[]{donor});
                        if(!(bool)stones.GetType().GetMethod("h",all).Invoke(stones,null))throw new Exception("No eligible empty stone and mana tank");
                        stones.GetType().GetMethod("i",all).Invoke(stones,null);
                        continue;
                    }
                    if(args[1]=="configure")
                    {
                        var profile=services.GetType().GetField("m",all).GetValue(services);
                        var items=(System.Collections.IDictionary)profile.GetType().GetField("h",all).GetValue(profile);
                        items["Major Mana Stone"]=Enum.ToObject(tank.GetType("fs"),8);
                        stones.GetType().GetMethod("b",all,null,Type.EmptyTypes,null).Invoke(stones,null);
                    }
                    var full=(System.Collections.IList)stones.GetType().GetField("b",all).GetValue(stones);
                    var empty=(System.Collections.IList)stones.GetType().GetField("a",all).GetValue(stones);
                    int id=int.Parse(args[2]);bool charged=args[3]=="full";
                    if(full.Contains(id)!=charged||empty.Contains(id)==charged)
                        throw new Exception("vTank classified stone "+id+" incorrectly, expected "+args[3]);
                    continue;
                }
                if(line.StartsWith("LOOTRULES\t"))
                {
                    const BindingFlags fields=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var classic=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="VTClassic");
                    var type=classic.GetType("VTClassic.LootCore");
                    var rules=type.GetField("LootRules",fields).GetValue(type.GetField("Instance",fields).GetValue(null));
                    var loaded=(System.Collections.ICollection)rules.GetType().GetField("Rules",fields).GetValue(rules);
                    if(loaded.Count!=int.Parse(line.Split('\t')[1]))throw new Exception("Classic Looter loaded "+loaded.Count+" rules.");
                    Console.WriteLine("Classic Looter verified "+loaded.Count+" rules");
                    continue;
                }
                if(line.StartsWith("PLANSELF\t"))
                {
                    // Ask the original buff planner about a configured self spell with a three-minute renewal window.
                    var args=line.Split('\t');
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var planner=services.GetType().GetField("k",all).GetValue(services);
                    var type=planner.GetType();
                    var entries=(System.Collections.IList)type.GetField("e",all).GetValue(planner);
                    var entry=Activator.CreateInstance(type.GetNestedType("c",all),all,null,new object[]{43,int.Parse(args[1])},null);
                    var threshold=type.GetField("b",all);
                    var oldValue=threshold.GetValue(planner);
                    entries.Add(entry);
                    try
                    {
                        threshold.SetValue(planner,180);
                        var reference=typeof(int).MakeByRefType();
                        var spell=type.GetMethod("a",all,null,new[]{reference,reference},null).Invoke(planner,new object[]{0,0});
                        int chosen=spell==null?0:(int)spell.GetType().GetProperty("Id").GetValue(spell,null);
                        if(chosen!=int.Parse(args[2]))throw new Exception("Original buff planner chose "+chosen+"; expected "+args[2]+" for "+args[1]);
                        Console.WriteLine("Login buff plan verified "+args[1]+" -> "+chosen);
                    }
                    finally{entries.Remove(entry);threshold.SetValue(planner,oldValue);}
                    continue;
                }
                if(line.StartsWith("ITEMTIMER\t"))
                {
                    var args=line.Split('\t');
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var catalog=services.GetType().GetField("f",all).GetValue(services);
                    var timers=services.GetType().GetField("j",all).GetValue(services);
                    var spell=catalog.GetType().GetMethod("c",all,null,new[]{typeof(int)},null).Invoke(catalog,new object[]{int.Parse(args[2])});
                    var remaining=(TimeSpan)timers.GetType().GetMethod("a",all,null,new[]{typeof(int),spell.GetType()},null)
                        .Invoke(timers,new object[]{int.Parse(args[1]),spell});
                    if(Math.Abs(remaining.TotalSeconds-int.Parse(args[3]))>5)
                        throw new Exception("Remaining original item buff "+args[2]+" was "+remaining+"; expected "+args[3]+" seconds.");
                    Console.WriteLine("Item timer verified "+args[2]+" "+remaining);continue;
                }
                if(line=="OPENNEXTCORPSE" || line=="NOELIGIBLECORPSE" || line=="CLOSELOOTEDCORPSE")
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="uTank2");
                    if(line!="CLOSELOOTEDCORPSE")
                    {
                        var rule=tank.GetType("bj");
                        using(var instance=(IDisposable)Activator.CreateInstance(rule,new object[]{0,5.0/240.0}))
                        {
                            bool eligible=(bool)rule.GetMethod("a",all,null,Type.EmptyTypes,null).Invoke(instance,null);
                            if(line=="NOELIGIBLECORPSE")
                            {
                                if(eligible)throw new Exception("The original OpenCorpse rule still selected a corpse.");
                                continue;
                            }
                            if(!eligible)
                                throw new Exception("The original OpenCorpse rule found no eligible corpse.");
                            rule.GetMethod("a",all,null,new[]{typeof(bool)},null).Invoke(instance,new object[]{true});
                        }
                    }
                    else
                    {
                        var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                        var loot=services.GetType().GetField("s",all).GetValue(services);
                        if(!(bool)loot.GetType().GetMethod("f",all,null,Type.EmptyTypes,null).Invoke(loot,null))
                            throw new Exception("The original looter still has items outstanding.");
                        var corpses=services.GetType().GetField("r",all).GetValue(services);
                        corpses.GetType().GetMethod("b",all,null,Type.EmptyTypes,null).Invoke(corpses,null);
                    }
                    continue;
                }
                if(line.StartsWith("SALVAGESTEP\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var salvage=services.GetType().GetField("u",all).GetValue(services);
                    int item=int.Parse(line.Split('\t')[1]);
                    // Queue the loot decision, then run the original SalvageItems rule.
                    salvage.GetType().GetMethod("c",all,null,new[]{typeof(int)},null).Invoke(salvage,new object[]{item});
                    var rule=tank.GetType("ar");
                    using(var instance=(IDisposable)Activator.CreateInstance(rule,new object[]{0}))
                    {
                        if(!(bool)rule.GetMethod("a",all,null,Type.EmptyTypes,null).Invoke(instance,null))
                            throw new Exception("Original vTank did not find the Ust and queued inventory item.");
                        rule.GetMethod("a",all,null,new[]{typeof(bool)},null).Invoke(instance,new object[]{true});
                    }
                    continue;
                }
                if(line=="LOOTSTEP" || line.StartsWith("METASTEP\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var loot=line=="LOOTSTEP";
                    var controller=services.GetType().GetField(loot?"s":"at",all).GetValue(services);
                    controller.GetType().GetMethod(loot?"a":"h",all,null,Type.EmptyTypes,null).Invoke(controller,null);
                    if(!loot)
                    {
                        string state=(string)controller.GetType().GetField("g",all).GetValue(controller);
                        if(Array.IndexOf(line.Split('\t'),state)<1)throw new Exception("Unexpected original meta state "+state+" after "+line);
                        Console.WriteLine("Meta evaluated to "+state);
                    }
                    continue;
                }
                if(line.StartsWith("TRACK\t"))
                {
                    var args=line.Split('\t');
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var core=tank.GetType("uTank2.PluginCore");
                    var services=core.GetField("dz",all).GetValue(null);
                    var state=services.GetType().GetField(args[1]=="aura"?"a":args[1]=="looter"?"ah":"q",all).GetValue(services);
                    int expected=int.Parse(args[3]),actual;
                    if(args[1]=="aura")
                    {
                        var entries=(System.Collections.IDictionary)state.GetType().GetField("a",all).GetValue(state);
                        var active=entries[int.Parse(args[2])];
                        actual=active==null?0:(int)active.GetType().GetProperty("Difficulty").GetValue(active,null);
                        double expectedAge=args.Length>4?int.Parse(args[4]):-15;
                        if(active!=null && (double)active.GetType().GetProperty("ElapsedTimeAtLastUpdate").GetValue(active,null)!=expectedAge)
                            throw new Exception("Wrong active buff age.");
                    }
                    else if(args[1]=="looter")
                        actual=((System.Collections.ICollection)state.GetType().GetField("c",all).GetValue(state)).Count;
                    else if(args[1]=="corpse")
                    {
                        var looter=services.GetType().GetField("r",all).GetValue(services);
                        actual=(int)looter.GetType().GetField("j",all).GetValue(looter);
                    }
                    else if(args[1]=="pendingloot")
                    {
                        var lootList=services.GetType().GetField("s",all).GetValue(services);
                        actual=(int)lootList.GetType().GetField("h",all).GetValue(lootList);
                    }
                    else if(args[1]=="stack")
                        actual=(int)core.GetMethod("FWorldTracker_CountStackedInventoryObjectsWithName").Invoke(core.GetField("PC",all).GetValue(null),new object[]{args[2]});
                    else
                    {
                        var obj=state.GetType().GetMethod("f",all,null,new[]{typeof(int)},null).Invoke(state,new object[]{int.Parse(args[2])});
                        var stats=(System.Collections.IDictionary)obj.GetType().GetField("a",all).GetValue(obj);
                        actual=Convert.ToInt32(stats[226492418]);
                    }
                    if(actual!=expected&&args[1]=="looter")
                    {
                        var t=host.GetType("Legacy.TankLooter");
                        foreach(string key in new[]{"filename","provider","Fingerprint"})Console.Error.WriteLine(key+" "+(t.GetField(key,all)!=null?t.GetField(key,all).GetValue(null):t.GetProperty(key,all).GetValue(null,null)));
                    }
                    if(actual!=expected)throw new Exception("vTank "+args[1]+" expected "+expected+", got "+actual);
                    Console.WriteLine("TRACK verified "+args[1]+" "+actual);continue;
                }
                if(line.StartsWith("MONITOR\t")||line.StartsWith("MONSTERHP\t"))
                {
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var tracker=services.GetType().GetField("ao",all).GetValue(services);
                    int value=int.Parse(line.Split('\t')[1]);
                    if(line.StartsWith("MONITOR"))
                        tracker.GetType().GetMethod("b",all,null,new[]{typeof(int)},null).Invoke(tracker,new object[]{value});
                    else if((int)tracker.GetType().GetField("b",all).GetValue(tracker)!=value)
                        throw new Exception("Monster health did not match the server reply: "+value);
                    Console.WriteLine("Verified "+line);
                    continue;
                }
                if(line.StartsWith("CHECKDOOR\t"))
                {
                    var parts=line.Split('\t');
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var tracker=services.GetType().GetField("q",all).GetValue(services);
                    var door=tracker.GetType().GetMethod("f",all,null,new[]{typeof(int)},null).Invoke(tracker,new object[]{78});
                    if(door==null)throw new Exception("Door missing from vTank's world tracker.");
                    var openFlag=door.GetType().GetField("l",all);
                    if(parts.Length>2 && parts[2]=="bootstrap" && !(bool)openFlag.GetValue(door))
                        throw new Exception("The original create handler missed an already open door.");
                    var rule=tank.GetType("b7");
                    using(var instance=(IDisposable)Activator.CreateInstance(rule,new object[]{0}))
                    {
                        bool eligible=(bool)rule.GetMethod("e",all,null,Type.EmptyTypes,null).Invoke(instance,null);
                        bool open=(bool)openFlag.GetValue(door);
                        if(eligible!=(parts[1]=="closed") || open!=(parts[1]=="open"))
                            throw new Exception("Expected "+parts[1]+" door, got open="+open+" eligible="+eligible);
                        if(eligible && parts.Length>2 && parts[2]=="use")rule.GetMethod("a",all,null,new[]{typeof(bool)},null).Invoke(instance,new object[]{true});
                    }
                    Console.WriteLine("Verified "+line);continue;
                }
                if(line.StartsWith("CHECKBUSY\t"))
                {
                    var parts=line.Split('\t');
                    var manager=host.GetType("Decal.Adapter.CoreManager");
                    var hooks=manager.GetProperty("Actions").GetValue(manager.GetProperty("Current").GetValue(null,null),null);
                    var type=hooks.GetType();
                    if((int)type.GetProperty("BusyState").GetValue(hooks,null)!=int.Parse(parts[1])||
                        (int)type.GetProperty("BusyStateId").GetValue(hooks,null)!=int.Parse(parts[2]))
                        throw new Exception("Inventory busy state did not follow the session.");
                    continue;
                }
                if(line=="CHECKGEOMETRY")
                {
                    const BindingFlags all=BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var bridge=host.GetType("Legacy.TankGeometry");
                    var sequence=bridge.GetField("serial",all);
                    var pet=tank.GetType("bm").GetMethod("a",all,null,Type.EmptyTypes,null);
                    var shot=tank.GetType("cz").GetMethod("a",all,null,new[]{tank.GetType("l"),typeof(int),tank.GetType("ha")},null);
                    var settings=tank.GetType("f3");
                    var value=tank.GetType("gy");
                    var write=settings.GetMethod("a",all,null,new[]{typeof(string),value},null);
                    var boolean=value.GetMethod("a",all,null,new[]{typeof(bool)},null);
                    bool enabled=(bool)settings.GetMethod("k",all,null,new[]{typeof(string)},null).Invoke(null,new object[]{"UseProjectileAwareness"});
                    try
                    {
                        foreach(bool clear in new[]{false,true})
                        {
                            write.Invoke(null,new object[]{"UseProjectileAwareness",boolean.Invoke(null,new object[]{true})});
                            foreach(int kind in new[]{0,1,2,3})
                            {
                                bridge.GetMethod("Reset",all).Invoke(null,null);
                                int previous=(int)sequence.GetValue(null);
                                var reply=new System.Threading.Thread(delegate(){
                                    if(!System.Threading.SpinWait.SpinUntil(()=>previous!=(int)sequence.GetValue(null),1000))return;
                                    bridge.GetMethod("TryReceive",all).Invoke(null,new object[]{"GEOMETRY\t"+sequence.GetValue(null)+(clear?"\t1":"\t0")});
                                });
                                reply.Start();
                                bool actual=kind==0?(bool)pet.Invoke(null,null):(bool)shot.Invoke(null,new object[]{
                                    Enum.ToObject(tank.GetType("l"),kind),75,Enum.ToObject(tank.GetType("ha"),2)});
                                reply.Join();
                                if(actual!=clear||previous==(int)sequence.GetValue(null))throw new Exception("Incorrect geometry result for kind "+kind);
                            }
                        }
                        write.Invoke(null,new object[]{"UseProjectileAwareness",boolean.Invoke(null,new object[]{false})});
                        int before=(int)sequence.GetValue(null);
                        if(!(bool)shot.Invoke(null,new object[]{Enum.ToObject(tank.GetType("l"),1),75,Enum.ToObject(tank.GetType("ha"),2)})||
                            before!=(int)sequence.GetValue(null))throw new Exception("Disabled projectile awareness queried geometry.");
                    }
                    finally {write.Invoke(null,new object[]{"UseProjectileAwareness",boolean.Invoke(null,new object[]{enabled})});}
                    Console.WriteLine("GEOMETRY verified pet, bolt, arc and arrow");continue;
                }
                if(line.StartsWith("RANGEMETERS\t"))
                {
                    double expected=double.Parse(line.Split('\t')[1],System.Globalization.CultureInfo.InvariantCulture);
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var distance=tank.GetType("f9").GetMethod("a",BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Static,
                        null,new[]{typeof(int),typeof(int),typeof(bool)},null);
                    double mapUnits=(double)distance.Invoke(null,new object[]{75,43,true});
                    if(Math.Abs(mapUnits*240-expected)>.002 || (expected!=5 && (mapUnits<=5.0/240)!=(expected<=5)))
                        throw new Exception("vTank target distance in meters: "+mapUnits*240+", expected "+expected);
                    if(expected!=5)
                    {
                        const BindingFlags all=BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Instance|BindingFlags.Static;
                        var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                        var tracker=services.GetType().GetField("q",all).GetValue(services);
                        var target=tracker.GetType().GetMethod("f",all,null,new[]{typeof(int)},null).Invoke(tracker,new object[]{75});
                        var filter=tank.GetType("f7");
                        var check=filter.GetMethod("a",all,null,new[]{target.GetType(),typeof(double),typeof(double),typeof(bool)},null);
                        double configured=(double)tank.GetType("f3").GetMethod("i",all,null,new[]{typeof(string)},null)
                            .Invoke(null,new object[]{"AttackDistance"});
                        if(Math.Abs(configured*240-5)>.001)throw new Exception("Monster Range field did not apply five meters: "+configured*240);
                        int diagnostic=Convert.ToInt32(check.Invoke(Activator.CreateInstance(filter,true),new object[]{target,configured,0d,false}));
                        // 0-2 are earlier target eligibility failures, 3=too far and 4=too close.
                        if(expected>5?diagnostic!=3:diagnostic<=4)
                            throw new Exception("vTank five-meter target check at "+expected+" m returned "+diagnostic);
                    }
                    Console.Error.WriteLine("vTank target distance verified: "+expected+" m");
                    continue;
                }
                if(line.StartsWith("CHECKROUTETURN\t"))
                {
                    const BindingFlags all=BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Static|BindingFlags.Instance;
                    var fields=line.Split('\t');
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var services=tank.GetType("uTank2.PluginCore").GetField("dz",all).GetValue(null);
                    var point=Activator.CreateInstance(tank.GetType("uTank2.sCoord"),new object[]{
                        double.Parse(fields[1],System.Globalization.CultureInfo.InvariantCulture),
                        double.Parse(fields[2],System.Globalization.CultureInfo.InvariantCulture),.05002});
                    var waypoint=Activator.CreateInstance(tank.GetType("fn"),all,null,new[]{point},null);
                    var controller=tank.GetType("fd");
                    var nav=Activator.CreateInstance(controller,all,null,new object[]{services,"NavCloseStopRange","NavFarStopRange"},null);
                    var window=host.GetType("Companion").GetField("window",all);
                    var previous=window.GetValue(null);
                    using(var receiver=(Form)Activator.CreateInstance(host.GetType("Companion+ClientWindow"),true))
                    {
                        window.SetValue(null,receiver);
                        // The headless driver entered the world before this test window existed.
                        // Give the original key dispatcher a fresh instance and the receiver handle.
                        var keyService=services.GetType().GetField("n",all);
                        var previousKeys=keyService.GetValue(services);
                        var keys=Activator.CreateInstance(keyService.FieldType,true);
                        keyService.FieldType.GetField("b",all).SetValue(keys,receiver.Handle.ToInt32());
                        keyService.SetValue(services,keys);
                        try
                        {
                            controller.GetMethod("a",all,null,new[]{tank.GetType("bz")},null).Invoke(nav,new[]{waypoint});
                            controller.GetMethod("a",all,null,Type.EmptyTypes,null).Invoke(nav,null);
                            Application.DoEvents();
                        }
                        finally
                        {
                            // This extra navigator belongs to the probe, outside vTank's rule list.
                            // Release its timer before PluginTermComplete disposes the timer service.
                            try{((IDisposable)nav).Dispose();Application.DoEvents();}
                            finally
                            {
                                keyService.SetValue(services,previousKeys);
                                window.SetValue(null,previous);
                                ((IDisposable)keys).Dispose();
                            }
                        }
                    }
                    continue;
                }
                if(line=="CHECKCOMBAT")
                {
                    const BindingFlags all=BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Static|BindingFlags.Instance;
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    var native=tank.GetType("f9");
                    var hooks=host.GetType("Decal.Adapter.Wrappers.HooksWrapper");
                    var position=native.GetMethod("a",all,null,new[]{typeof(int),hooks},null);
                    var coord=position.Invoke(null,new object[]{75,null});
                    var nowhere=position.Invoke(null,new object[]{-777,null});
                    var expected=native.GetMethod("a",all,null,new[]{typeof(double),typeof(double),typeof(double),typeof(int)},null)
                        .Invoke(null,new object[]{32d,91d,(double)(12f/240f),2095644713});
                    foreach(string field in new[]{"x","y","z","invalid"})
                    {
                        var f=coord.GetType().GetField(field,all);
                        if(Math.Abs(Convert.ToDouble(f.GetValue(coord))-Convert.ToDouble(f.GetValue(expected)))>1e-7)throw new Exception("Object position mismatch: "+field+" "+f.GetValue(coord)+" vs "+f.GetValue(expected));
                    }
                    var playerCoord=position.Invoke(null,new object[]{43,null});
                    if((bool)playerCoord.GetType().GetField("invalid",all).GetValue(playerCoord))throw new Exception("Live player has no position.");
                    if(!(bool)nowhere.GetType().GetField("invalid",all).GetValue(nowhere))throw new Exception("Missing target has a position.");
                    var core=tank.GetType("uTank2.PluginCore");
                    var services=core.GetField("dz",all).GetValue(null);
                    var tracker=services.GetType().GetField("q",all).GetValue(services);
                    var monster=tracker.GetType().GetMethod("f",all,null,new[]{typeof(int)},null).Invoke(tracker,new object[]{75});
                    var point=monster.GetType().GetMethod("b",all,null,new[]{hooks},null).Invoke(monster,new object[]{null});
                    var canonical=point.GetType().GetMethod("a",all,null,new[]{typeof(float),typeof(float),typeof(float),typeof(int)},null)
                        .Invoke(null,new object[]{32f,91f,12f/240f,2095644713});
                    foreach(var f in point.GetType().GetFields(all))
                        if(!f.IsStatic&&Math.Abs(Convert.ToDouble(f.GetValue(point))-Convert.ToDouble(f.GetValue(canonical)))>1e-7)throw new Exception("Monster tracker position mismatch: "+f.Name);
                    native.GetMethod("b",all,null,new[]{typeof(int),typeof(int)},null).Invoke(null,new object[]{1328,43});
                    if(!(bool)native.GetMethod("a",all,null,new[]{typeof(float)},null).Invoke(null,new object[]{0.75f})||
                        !(bool)native.GetMethod("k",all,null,new[]{typeof(int)},null).Invoke(null,new object[]{2})||
                        !(bool)native.GetMethod("a",all,null,new[]{typeof(int),typeof(float)},null).Invoke(null,new object[]{2,-1f})||
                        !(bool)native.GetMethod("d",all,null,Type.EmptyTypes,null).Invoke(null,null))throw new Exception("vTank combat bridge returned failure.");
                    // Deliver the same WM_KEYDOWN/UP messages used by the original approach routine.
                    var keyType=tank.GetType("br");
                    var post=tank.GetType("ab").GetMethod("a",all,null,new[]{typeof(int),keyType,typeof(bool)},null);
                    using(var receiver=(Form)Activator.CreateInstance(host.GetType("Companion+ClientWindow"),true))
                    {
                        foreach(int arrow in new[]{37,38,39})
                        foreach(bool down in new[]{true,false})
                        {
                            post.Invoke(null,new object[]{receiver.Handle.ToInt32(),Enum.ToObject(keyType,arrow),down});
                            Application.DoEvents();
                        }
                    }
                    var actions=host.GetType("Decal.Adapter.CoreManager").GetProperty("Current").GetValue(null,null);
                    var wrapper=actions.GetType().GetProperty("Actions").GetValue(actions,null);
                    foreach(bool run in new[]{true,false})hooks.GetMethod("SetAutorun").Invoke(wrapper,new object[]{run});
                    // Run the installed macro's attack controller with its own profile settings.
                    Console.WriteLine("MELEE begin");
                    var combat=services.GetType().GetField("w",all).GetValue(services);
                    var type=combat.GetType();
                    type.GetMethod("a",all,null,new[]{typeof(int),typeof(float),tank.GetType("uTank2.MySpell")},null)
                        .Invoke(combat,new object[]{75,0.66f,null});
                    type.GetMethod("a",all,null,Type.EmptyTypes,null).Invoke(combat,null);
                    type.GetMethod("b",all,null,Type.EmptyTypes,null).Invoke(combat,null);
                    Console.WriteLine("MELEE end");
                    continue;
                }
                if(line.StartsWith("PHASE ")){Console.WriteLine(line);continue;}
                if(line.StartsWith("CHECKBUFF\t"))
                {
                    var tank=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="uTank2");
                    const BindingFlags all=BindingFlags.Instance|BindingFlags.Static|BindingFlags.Public|BindingFlags.NonPublic;
                    var core=tank.GetType("uTank2.PluginCore");
                    var services=core.GetField("dz",all).GetValue(null);
                    var catalog=services.GetType().GetField("f",all).GetValue(services);
                    var selector=services.GetType().GetField("i",all).GetValue(services);
                    var args=line.Split('\t');
                    var spell=catalog.GetType().GetMethod("c",all,null,new[]{typeof(int)},null).Invoke(catalog,new object[]{int.Parse(args[1])});
                    var chosen=selector.GetType().GetMethod("a",all,null,new[]{spell.GetType(),typeof(bool)},null).Invoke(selector,new object[]{spell,false});
                    int id=chosen==null?0:(int)chosen.GetType().GetProperty("Id").GetValue(chosen,null);
                    if(id!=int.Parse(args[2]))
                    {
                        var tracker=services.GetType().GetField("q",all).GetValue(services);
                        var known=tracker.GetType().GetField("y",all).GetValue(tracker);
                        var pc=core.GetField("PC",all).GetValue(null);
                        var scarabs=core.GetMethod("FWorldTracker_CountStackedInventoryObjectsWithName").Invoke(pc,new object[]{"Lead Scarab"});
                        var candidate=catalog.GetType().GetMethod("c",all,null,new[]{typeof(int)},null).Invoke(catalog,new object[]{int.Parse(args[2])});
                        if(candidate!=null)
                            foreach(string prop in new[]{"Id","Name","RealFamily","Quality","Difficulty","HasScarabsInInventory","isValid"})
                                Console.Error.WriteLine("Candidate "+prop+"="+candidate.GetType().GetProperty(prop,all).GetValue(candidate,null));
                        var skill=tank.GetType("uTank2.eGameSkillID");
                        Console.Error.WriteLine("Creature magic="+tank.GetType("f9").GetMethod("a",all,null,new[]{skill,typeof(bool)},null).Invoke(null,new object[]{Enum.ToObject(skill,31),true}));
                        throw new Exception("Original vTank buff selector returned "+id+"; expected "+args[2]+
                            ", known="+known.GetType().GetMethod("Contains").Invoke(known,new object[]{int.Parse(args[1])})+
                            ", family="+spell.GetType().GetProperty("RealFamily").GetValue(spell,null)+", scarabs="+scarabs+
                            ", components="+spell.GetType().GetProperty("HasScarabsInInventory").GetValue(spell,null));
                    }
                    Console.WriteLine("BUFF verified "+id);
                    continue;
                }
                if(line=="CHECKBAR" || line=="VERIFYBAR" || line=="HIDEBAR")
                {
                    var api=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="VirindiViewService");
                    if(line!="VERIFYBAR")
                    {
                        var list=(System.Collections.IList)api.GetType("VirindiViewService.Service").GetField("Views").GetValue(null);
                        foreach(var view in list)
                            if((bool)view.GetType().GetProperty("ShowInBar").GetValue(view,null)){toolbarView=view;break;}
                        if(toolbarView==null)throw new Exception("No visible toolbar entry.");
                        toolbarView.GetType().GetProperty("Visible").SetValue(toolbarView,false,null);
                        if(line=="HIDEBAR")continue;
                        return "OPEN\t"+toolbarView.GetType().GetProperty("ToolbarId").GetValue(toolbarView,null);
                    }
                    if(!(bool)toolbarView.GetType().GetProperty("Visible").GetValue(toolbarView,null))throw new Exception("Toolbar did not reopen the view.");
                    Console.WriteLine("BAR OPEN verified");
                    activeForm=(Form)api.GetType("VirindiViewService.ViewProperties").GetField("Window",BindingFlags.Instance|BindingFlags.NonPublic).GetValue(toolbarView);
                    if(activeForm.Visible)throw new Exception("VVS opened a separate Windows form.");
                    if(activeForm.Controls.Count==0)throw new Exception("The plugin window is empty.");
                    continue;
                }
                if(line.StartsWith("SEEDEDITORKEY\t") || line.StartsWith("CHECKEDITORKEY\t"))
                {
                    var parts=line.Split('\t');
                    var original=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetType("VirindiHotkeySystem.PluginCore")!=null);
                    var type=original.GetType("VirindiHotkeySystem.VHotkeySystem",true);
                    var editor=type.GetProperty("InstanceReal").GetValue(null,null);
                    var keyType=original.GetType("VirindiHotkeySystem.VHotkeyInfo",true);
                    int expected=int.Parse(parts[3]);
                    if(parts[0]=="SEEDEDITORKEY")
                    {
                        var seed=Activator.CreateInstance(keyType,parts[1],true,parts[2],"Editor-owned binding",expected,false,false,false);
                        type.GetMethod("AddHotkey").Invoke(editor,new[]{seed});
                    }
                    else
                    {
                        var key=type.GetMethod("GetHotkeyByName",new[]{typeof(string),typeof(string)}).Invoke(editor,new[]{parts[1],parts[2]});
                        int actual=key==null?-1:(int)keyType.GetProperty("VirtualKey").GetValue(key,null);
                        if(actual!=expected)throw new Exception("Expected "+parts[1]+"/"+parts[2]+" to have key "+expected+", got "+actual);
                        Console.WriteLine("EDITOR KEY verified "+parts[1]+"/"+parts[2]+" "+actual);
                    }
                    continue;
                }
                if(line.StartsWith("CHECKCHORD\t"))
                {
                    var parts=line.Split('\t');
                    var name=System.Text.Encoding.UTF8.GetString(Convert.FromBase64String(parts[1]));
                    var keys=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="VirindiHotkeySystem")
                        .GetType("VirindiHotkeySystem.VHotkeySystem");
                    var registered=(Array)keys.GetProperty("Registered").GetValue(keys.GetField("Instance").GetValue(null),null);
                    bool matched=false;
                    foreach(var key in registered)
                    {
                        var type=key.GetType();
                        if((string)type.GetProperty("HotkeyName").GetValue(key,null)==name &&
                            (int)(Keys)type.GetProperty("Shortcut").GetValue(key,null)==int.Parse(parts[2]))matched=true;
                    }
                    if(!matched)throw new Exception("Edited chord did not reach "+name);
                    Console.WriteLine("CHORD verified "+name);
                    continue;
                }
                if(line=="FOCUSVIEW" || line.StartsWith("FOCUSVIEW\t"))
                {
                    activeView=toolbarView;
                    if(line!="FOCUSVIEW")
                    {
                        string title=line.Substring("FOCUSVIEW\t".Length);
                        var views=(System.Collections.IEnumerable)toolbarView.GetType().GetMethod("GetAllViews").Invoke(null,null);
                        activeView=null;
                        foreach(var candidate in views)
                            if((string)candidate.GetType().GetProperty("Title").GetValue(candidate,null)==title &&
                                (bool)candidate.GetType().GetProperty("Visible").GetValue(candidate,null)){activeView=candidate;break;}
                        if(activeView==null)throw new Exception("No open view named "+title);
                    }
                    activeForm=(Form)activeView.GetType().GetField("Window",BindingFlags.NonPublic|BindingFlags.Instance).GetValue(activeView);
                    continue;
                }
                if(line.StartsWith("RESIZE\t"))
                {
                    var view=activeView??toolbarView;
                    var viewId=view.GetType().GetProperty("ToolbarId").GetValue(view,null);
                    pending.Enqueue("VIEWS");
                    return "INPUT\t"+viewId+"\t0\tresize\t"+line.Substring(7);
                }
                if(line.StartsWith("UI\t"))
                {
                    string[] f=line.Split('\t');
                    Control c=activeForm.Controls.Find(f[2],true)[0];
                    // Navigate enclosing tab pages through the same typed input as Slate.
                    var pages=new System.Collections.Generic.Stack<TabPage>();
                    for(Control parent=c.Parent;parent!=null;parent=parent.Parent)
                        if(parent is TabPage)pages.Push((TabPage)parent);
                    foreach(var page in pages)
                    {
                        var tabs=(TabControl)page.Parent;
                        if(tabs.SelectedTab!=page)GameAction(tabs,"tab\t"+tabs.TabPages.IndexOf(page),c);
                    }
                    if(f[1]=="edit")GameAction(c,"edit\t"+Convert.ToBase64String(System.Text.Encoding.UTF8.GetBytes(f[3])));
                    else if(f[1]=="pointer-center")
                    {
                        var view=activeView??toolbarView;
                        var control=view.GetType().GetProperty("Item").GetValue(view,new object[]{f[2]});
                        var region=(System.Drawing.Rectangle)control.GetType().GetProperty("ClipRegion").GetValue(control,null);
                        string coords="\t"+(region.Left+region.Width/2)+"\t"+(region.Top+region.Height/2)+"\t1\t0";
                        GameAction(c,"pointer\tdown"+coords);
                        GameAction(c,"pointer\tup"+coords);
                    }
                    else if(f[1]=="key")
                    {
                        string prefix="INPUT\t"+toolbarView.GetType().GetProperty("ToolbarId").GetValue(toolbarView,null)+"\t0\tkey\t";
                        pending.Enqueue(prefix+"1\t"+f[3]);pending.Enqueue(prefix+"0\t"+f[3]);
                    }
                    else if(f[1]=="click")GameAction(c,"click");
                    else if(f[1]=="choice-name")
                    {
                        int index=((ComboBox)c).FindStringExact(f[3]);
                        if(index<0)throw new Exception("Missing choice "+f[3]+" in "+f[2]);
                        GameAction(c,"choice\t"+index);
                    }
                    else if(f[1]=="tab" || f[1]=="choice" || f[1]=="slide")GameAction(c,f[1]+"\t"+f[3]);
                    else if(f[1]=="row" || f[1]=="select")
                    {
                        bool found=false;
                        var list=(ListView)c;
                        foreach(ListViewItem item in list.Items)
                            foreach(ListViewItem.ListViewSubItem sub in item.SubItems)
                                if(sub.Text==f[3])
                                {
                                    found=true;
                                    if(f[1]=="select")GameAction(c,"cell\t"+item.Index+"\t"+(f.Length==5?int.Parse(f[4]):item.SubItems.IndexOf(sub)));
                                }
                        if(!found)throw new Exception("Missing list entry "+f[3]+" in "+f[2]);
                        Console.WriteLine("ROW verified "+f[3]);
                    }
                    else throw new Exception("Unknown UI probe "+f[1]);
                    if(pending.Count!=0)return pending.Dequeue();
                    Application.DoEvents();
                    continue;
                }
                if(line!="CHECK" && line!="TICK")return line;
                var frame=(Action)host.GetType("Companion").GetField("Frame",BindingFlags.Static|BindingFlags.NonPublic).GetValue(null);
                for(int tick=0;tick<30;tick++)
                {
                    System.Threading.Thread.Sleep(20);
                    frame();
                    Application.DoEvents();
                }
                if(line=="CHECK")
                {
                    var views=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="VirindiViewService");
                    var list=(System.Collections.IList)views.GetType("VirindiViewService.Service").GetField("Views").GetValue(null);
                    if(list.Count==0)throw new Exception("No main plugin view.");
                    var form=(Form)views.GetType("VirindiViewService.ViewProperties").GetField("Window",BindingFlags.Instance|BindingFlags.NonPublic).GetValue(list[0]);
                    var tabs=form.Controls[0] as TabControl ?? (TabControl)form.Controls.Find("nbkMain",true)[0];
                    form.PerformLayout();
                    if(tabs.Dock==DockStyle.Fill && tabs.Size!=form.ClientSize)
                        throw new Exception("Main notebook does not fill the original client area.");
                    int initial=tabs.SelectedIndex;
                    var handle=tabs.Handle;
                    for(int i=0;i<tabs.TabCount;i++){tabs.SelectedIndex=i;Application.DoEvents();}
                    tabs.SelectedIndex=initial;
                    if(tabs.TabCount<2)throw new Exception("Missing plugin tabs.");
                    Console.Error.WriteLine("VIEW "+form.Text+" tabs="+tabs.TabCount);
                    var hotkeys=Array.Find(AppDomain.CurrentDomain.GetAssemblies(),a=>a.GetName().Name=="VirindiHotkeySystem").GetType("VirindiHotkeySystem.VHotkeySystem");
                    var keys=(Array)hotkeys.GetProperty("Registered").GetValue(hotkeys.GetField("Instance").GetValue(null),null);
                    Console.Error.WriteLine("HOTKEYS "+keys.Length);
                }
                var paints=host.GetType("Decal.Adapter.Wrappers.HudRenderTarget").GetField("PaintCount",BindingFlags.Static|BindingFlags.NonPublic);
                Console.Error.WriteLine("PAINT "+paints.GetValue(null));
            }
            return null;
        }
    }
    delegate bool Callback(IntPtr hwnd,IntPtr param);
    [DllImport("user32.dll")] static extern bool EnumThreadWindows(uint thread,Callback callback,IntPtr data);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w,System.Text.StringBuilder text,int len);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr w,int m,IntPtr a,IntPtr b);
    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    // Close only a plugin error dialog on this test thread, never the user's windows.
    static void Watch(uint thread)
    {
        for(int i=0;i<300;i++)
        {
            System.Threading.Thread.Sleep(100);
            EnumThreadWindows(thread,delegate(IntPtr w,IntPtr ignored) {
                var name=new System.Text.StringBuilder(100);
                GetClassName(w,name,100);
                if(name.ToString()=="#32770") PostMessage(w,16,IntPtr.Zero,IntPtr.Zero);
                return true;
            },IntPtr.Zero);
        }
        Environment.Exit(5);
    }
    class Offline : System.Net.IWebRequestCreate
    {
        internal static int VersionRequests,DatabaseRequests;
        public System.Net.WebRequest Create(Uri url)
        {
            if(url.Host=="auth.virindi.net")
            {
                if(url.AbsolutePath=="/plugins/latest.php")System.Threading.Interlocked.Increment(ref VersionRequests);
                if(url.AbsolutePath=="/plugins/gamedb/get2.php")System.Threading.Interlocked.Increment(ref DatabaseRequests);
            }
            throw new System.Net.WebException("Offline compatibility test");
        }
    }
    [STAThread]
    static int Main(string[] args)
    {
        bool probe=(args.Length==3 || args.Length==4) && args[2]=="test";
        if(probe)
        {
            System.Net.WebRequest.RegisterPrefix("http://",new Offline());
            System.Net.WebRequest.RegisterPrefix("https://",new Offline());
            uint thread=GetCurrentThreadId();
            new System.Threading.Thread(delegate() {Watch(thread);}) {IsBackground=true}.Start();
            int count=0;
            AppDomain.CurrentDomain.FirstChanceException+=delegate(object s,System.Runtime.ExceptionServices.FirstChanceExceptionEventArgs e) {
                if(count++<25) Console.Error.WriteLine(e.Exception);
            };
        }
        var host = Assembly.LoadFrom(Path.GetFullPath(args[0])).GetType("DecalHost", true);
        if(probe && args.Length==4 && args[3]=="Integrator2Client.PluginCore")
            host.Assembly.GetType("Legacy.Integrator",true).GetField("Resolver",BindingFlags.Static|BindingFlags.NonPublic)
                .SetValue(null,new Func<string,System.Net.IPAddress[]>(delegate(string name) {
                    throw new System.Net.Sockets.SocketException((int)System.Net.Sockets.SocketError.HostNotFound);
                }));
        if(Environment.GetEnvironmentVariable("AC_TEST_SHARED_REPLIES")=="1")
            Console.SetIn((TextReader)Activator.CreateInstance(host.Assembly.GetType("DecalPipeInput",true),
                BindingFlags.Instance|BindingFlags.NonPublic,null,new object[]{Console.In},null));
        try
        {
            var flags = BindingFlags.Static | BindingFlags.NonPublic;
            if(args.Length==4 && args[2]=="fingerprint")
            {
                host.Assembly.GetType("Legacy.Registry").GetMethod("ReadCatalog",flags).Invoke(null,new object[]{Console.In});
                var check=new object[]{Path.GetFullPath(args[1]),args[3]=="-"?null:args[3],null};
                host.GetMethod("PreparePlugin",flags).Invoke(null,check);
                Console.WriteLine(check[2]);
                return 0;
            }
            if(args.Length==3 && args[2]=="discovery")
            {
                var file=Path.GetFullPath(args[1]);
                var hint=Convert.ToBase64String(System.Text.Encoding.UTF8.GetBytes(file));
                var choose=host.GetMethod("ChooseFile",flags);
                int count=0;
                Func<string,string> browse=delegate(string selected){count++;return selected;};
                foreach(string option in new[]{"--plugin","--browse"})
                {
                    var actual=(string)choose.Invoke(null,new object[]{new[]{"--parent","1",option,hint},browse});
                    if(actual!=file || count!=(option=="--plugin"?0:1))throw new Exception("Incorrect direct launch or picker path.");
                }
                var prepare=host.GetMethod("PreparePlugin",flags);
                var first=new object[]{file,null,null};
                if(prepare.Invoke(null,first)==null||((string)first[2]).Length!=64)throw new Exception("Start failed.");
                if(prepare.Invoke(null,new object[]{file,first[2],null})==null)throw new Exception("Saved start failed.");
                try{prepare.Invoke(null,new object[]{file,new string('0',64),null});throw new Exception("Changed DLL restored.");}
                catch(TargetInvocationException e){if(!(e.InnerException is InvalidDataException))throw;}
                return 0;
            }
            bool registered=args.Length==4 && args[2]=="registered";
            if(args.Length==4 && (probe||registered))
                host.Assembly.GetType("Legacy.Registry").GetMethod("ReadCatalog",flags).Invoke(null,new object[]{Console.In});
            var image = args[1].EndsWith(".dll",StringComparison.OrdinalIgnoreCase)
                ? host.GetMethod("PreparePlugin",flags).Invoke(null,new object[]{Path.GetFullPath(args[1]),null,null})
                : host.GetMethod("BindAdapter",flags).Invoke(null,new object[]{File.ReadAllBytes(args[1])});
            if (args.Length == 2 || probe || registered)
            {
                string seed=Environment.GetEnvironmentVariable("AC_TEST_TANK_PROFILES");
                if(probe&&!String.IsNullOrEmpty(seed))
                {
                    string target=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"uTank2");
                    Directory.CreateDirectory(target);
                    var companion=host.Assembly.GetType("Companion");
                    companion.GetMethod("SeedTankFiles",flags).Invoke(null,new object[]{seed,target,true});
                    companion.GetMethod("RestoreTankMacro",flags).Invoke(null,new object[]{seed,target,"Returning","World"});
                }
                var reader=probe?(TextReader)new ProbeReader(host.Assembly):Console.In;
                var type=args.Length==4?args[3]:null;
                string fixture=Environment.GetEnvironmentVariable("AC_TEST_VVS_FOLDER");
                if((probe||registered) && !String.IsNullOrEmpty(fixture))
                {
                    var skins=Activator.CreateInstance(host.Assembly.GetType("SavedVvsSkins"),BindingFlags.Instance|BindingFlags.NonPublic,null,
                        new object[]{Path.Combine(fixture,"vvs.s3db"),fixture,Environment.GetEnvironmentVariable("AC_TEST_VVS_LIBRARY"),"Minimalist",0},null);
                    host.GetMethod("RunWithSkins",flags).Invoke(null,new object[]{image,args[1],reader,type,skins});
                }
                else host.GetMethod("Run",flags).Invoke(null,new object[]{image,args[1],reader,type});
            }
            return 0;
        }
        catch (Exception e)
        {
            Console.Error.WriteLine(e.GetBaseException());
            var failed = e.GetBaseException() as ReflectionTypeLoadException;
            if (failed != null) foreach (var cause in failed.LoaderExceptions) Console.Error.WriteLine(cause);
            return 1;
        }
    }
}

static class MagProbe
{
    static object lastTank;
    sealed class Viewport : NativeWindow, IMessageFilter
    {
        public readonly System.Collections.Generic.List<string> Seen=new System.Collections.Generic.List<string>();
        public Viewport(){CreateHandle(new CreateParams{Caption="Mag compatibility test viewport",Width=640,Height=480});Application.AddMessageFilter(this);}
        // Observe messages addressed to this HWND before WinForms consumes dialog keys such as Enter.
        public bool PreFilterMessage(ref System.Windows.Forms.Message msg)
        {
            if(msg.HWnd!=Handle)return false;
            if(msg.Msg==0x100||msg.Msg==0x101)Seen.Add(msg.Msg+":"+msg.WParam.ToInt32());
            if(msg.Msg==0x201||msg.Msg==0x202)Seen.Add(msg.Msg+":"+msg.LParam.ToInt32());
            return false;
        }
    }
    static Viewport viewport;
    static int nextOrderedRecord;
    static object exporter;
    static string copiedExport;
    public static void Rule(object item,bool keep,bool salvage,string name){Console.WriteLine("MAGRULE "+keep+" "+salvage+" "+name);}
    public static void Activity(object value){Console.WriteLine("MAGACTIVITY "+value);}
    static Delegate Callback(Type type,string name)
    {
        var args=type.GetMethod("Invoke").GetParameters().Select(p=>System.Linq.Expressions.Expression.Parameter(p.ParameterType)).ToArray();
        var target=typeof(MagProbe).GetMethod(name);
        return System.Linq.Expressions.Expression.Lambda(type,System.Linq.Expressions.Expression.Call(target,args.Select((p,i)=>(System.Linq.Expressions.Expression)System.Linq.Expressions.Expression.Convert(p,target.GetParameters()[i].ParameterType))),args).Compile();
    }
    internal static bool Run(string line,Assembly host)
    {
        if(!line.StartsWith("MAGTEST\t"))return false;
        var fields=line.Split('\t');
        if(fields[1]=="export")
        {
            var plugin=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="MagTools");
            var type=plugin.GetType("MagTools.Inventory.InventoryExporter",true);
            const BindingFlags instance=BindingFlags.Instance|BindingFlags.NonPublic;
            if(fields[2]=="start")
            {
                var clipboard=host.GetType("Legacy.MagClient").GetField("WriteClipboard",BindingFlags.Static|BindingFlags.NonPublic);
                copiedExport=null;
                clipboard.SetValue(null,new Action<string>(text=>copiedExport=text));
                exporter=Activator.CreateInstance(type,true);
                var start=type.GetMethod("ExportToClipboard");
                start.Invoke(exporter,new object[]{Enum.ToObject(start.GetParameters()[0].ParameterType,1)});
            }
            type.GetMethod("Think",instance).Invoke(exporter,null);
            if(fields[2]!="start")
            {
                if((bool)type.GetField("isRunning",instance).GetValue(exporter))throw new Exception("Equipment export did not finish.");
                if(fields[2]=="worn" ? copiedExport==null||!copiedExport.Contains("Probe Sword")||copiedExport.Contains("Pack Item") : copiedExport!=null)
                    throw new Exception("Unexpected equipment export: "+copiedExport);
                Console.WriteLine("Verified Mag equipment export "+fields[2]);
            }
            return true;
        }
        if(fields[1]=="ordered")
        {
            if(Int32.Parse(fields[2])!=nextOrderedRecord++)throw new Exception("Lost or reordered input during shared query");
            if(nextOrderedRecord==768)Console.WriteLine("MAGORDER 768");
            return true;
        }
        if(fields[1]=="settingsimport")
        {
            var root=AppDomain.CurrentDomain.BaseDirectory;
            var src=Path.Combine(root,"retail-fixture");var dest=Path.Combine(root,"import-fixture");
            Directory.CreateDirectory(src);
            const string xml="<Mag-Tools><Window AccountName='Test account'/></Mag-Tools>";
            File.WriteAllText(Path.Combine(src,"Mag-Tools.xml"),xml);
            File.WriteAllText(Path.Combine(src,"Probe.utl"),"rules");
            File.WriteAllText(Path.Combine(src,"Inventory.log"),"fixture");
            var seed=host.GetType("Legacy.MagClient").GetMethod("SeedProfile",BindingFlags.NonPublic|BindingFlags.Static);
            seed.Invoke(null,new object[]{src,dest,"Mag-Tools"});
            string key;
            using(var sha=System.Security.Cryptography.SHA1.Create())key="ACUnreal-"+BitConverter.ToString(sha.ComputeHash(System.Text.Encoding.UTF8.GetBytes("Test account"))).Replace("-","");
            if(!File.ReadAllText(Path.Combine(dest,"Mag-Tools.xml")).Contains(key)||File.ReadAllText(Path.Combine(dest,"Probe.utl"))!="rules"||
                File.Exists(Path.Combine(dest,"Inventory.log"))||File.ReadAllText(Path.Combine(src,"Mag-Tools.xml"))!=xml)throw new Exception("Incorrect retail profile import.");
            File.WriteAllText(Path.Combine(dest,"Probe.utl"),"local changes");
            seed.Invoke(null,new object[]{src,dest,"Mag-Tools"});
            if(File.ReadAllText(Path.Combine(dest,"Probe.utl"))!="local changes")throw new Exception("Overwrote local profile.");
            Console.WriteLine("Isolated Mag retail settings and profile import verified");return true;
        }
        if(fields[1]=="chatsize")
        {
            var plugin=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="MagTools");
            var t=plugin.GetType("MagTools.Client.ChatSizeManager");
            var max=t.GetMethod("Maximize");var min=t.GetMethod("Minimize");
            if(!(bool)max.Invoke(null,new object[]{true})||(bool)max.Invoke(null,new object[]{false})||
                !(bool)min.Invoke(null,new object[]{false})||(bool)min.Invoke(null,new object[]{false}))throw new Exception("Mag chat sizing lost the original force or state behavior.");
            return true;
        }
        if(fields[1]=="window")
        {
            viewport=new Viewport();
            var mag=host.GetType("Legacy.MagClient");
            const BindingFlags flags=BindingFlags.Static|BindingFlags.NonPublic;
            mag.GetField("Window",flags).SetValue(null,viewport.Handle);
            var pid=mag.GetField("ParentPid",flags);
            pid.SetValue(null,-1);
            if((IntPtr)mag.GetMethod("ViewportWindow").Invoke(null,new object[]{null})==viewport.Handle)throw new Exception("Accepted a foreign window.");
            pid.SetValue(null,System.Diagnostics.Process.GetCurrentProcess().Id);
            return true;
        }
        if(fields[1]=="windowcheck")
        {
            Application.DoEvents();
            foreach(string expect in new[]{"256:13","257:13","256:19","257:19","256:115","257:115","256:123","257:123",
                "256:17","257:17","256:65","257:65","256:87","257:87","256:32","257:32","513:"+((23<<16)|31),"514:"+((23<<16)|31)})
                if(!viewport.Seen.Contains(expect))throw new Exception("Original MagTools viewport input absent: "+expect+"; saw "+string.Join(",",viewport.Seen));
            if(fields.Length>2&&fields[2]=="upstream"&&
                (viewport.Seen.Count(x=>x=="256:46")!=2||viewport.Seen.Count(x=>x=="257:46")!=2))throw new Exception("Upstream send del / attack_melee did not both reach the viewport: "+string.Join(",",viewport.Seen));
            Application.RemoveMessageFilter(viewport);viewport.DestroyHandle();viewport=null;
            Console.WriteLine("Original MagTools scoped viewport input verified");return true;
        }
        var tank=host.GetType("uTank2.PluginCore");var pc=tank.GetField("PC").GetValue(null);
        if(pc!=null)lastTank=pc;
        var itemTool=host.GetType("VirindiItemTool.PluginCore");
        if(fields[1]=="checkpoint")Console.WriteLine("MAGCHECK "+fields[2]);
        else if(fields[1]=="rule")
        {
            var mag=AppDomain.CurrentDomain.GetAssemblies().Single(a=>a.GetName().Name=="MagTools");
            var manager=host.GetType("Decal.Adapter.CoreManager");var core=manager.GetProperty("Current").GetValue(null,null);
            var world=manager.GetProperty("WorldFilter").GetValue(core,null);
            var item=world.GetType().GetProperty("Item").GetValue(world,new object[]{int.Parse(fields[2])});
            var args=Activator.CreateInstance(mag.GetType("MagTools.ItemInfo.ItemInfoIdentArgs"),new object[]{item,false,false});
            var type=mag.GetType("MagTools.ItemInfo.VirindiTankLootRuleProcessor");
            var callback=Callback(mag.GetType("MagTools.ItemInfo.ItemInfoCallback"),"Rule");
            type.GetMethod("GetLootRuleInfoFromItemInfo").Invoke(Activator.CreateInstance(type,true),new[]{args,callback});
        }
        else if(fields[1]=="invalidprofile")
        {
            var type=host.GetType("VTClassic.LootCore");var profile=Activator.CreateInstance(type);
            try{type.GetMethod("LoadProfile").Invoke(profile,new object[]{fields[2],false});throw new Exception("Malformed loot profile accepted");}
            catch(TargetInvocationException e){if(!(e.InnerException is InvalidOperationException)||!e.InnerException.Message.Contains("could not be read"))throw;}
            Console.WriteLine("MAGPROFILE invalid rejected");
        }
        else if(fields[1]=="profile")
        {
            var type=host.GetType("VTClassic.LootCore");var profile=Activator.CreateInstance(type);
            type.GetMethod("LoadProfile").Invoke(profile,new object[]{fields[2],false});
            var item=tank.GetMethod("FWorldTracker_GetWithID").Invoke(pc,new object[]{int.Parse(fields[3])});
            var decision=type.GetMethod("GetLootDecision").Invoke(profile,new[]{item});
            Console.WriteLine("MAGPROFILE "+decision.GetType().GetProperty("IsKeep").GetValue(decision,null)+" "+decision.GetType().GetProperty("RuleName").GetValue(decision,null));
            type.GetMethod("UnloadProfile").Invoke(profile,null);
        }
        else if(fields[1]=="spells")
        {
            var read=host.GetType("DesktopContext").GetMethod("ReadPortal",BindingFlags.Static|BindingFlags.NonPublic);
            var bytes=(byte[])read.Invoke(null,new object[]{0x0e00000e});
            var retail=Assembly.LoadFrom(fields[2]).GetType("Decal.Filters.SpellTable");
            var expected=Activator.CreateInstance(retail,BindingFlags.Instance|BindingFlags.NonPublic,null,new object[]{bytes},null);
            var manager=host.GetType("Decal.Adapter.CoreManager");var core=manager.GetProperty("Current").GetValue(null,null);
            var files=manager.GetProperty("FileService").GetValue(core,null);var table=files.GetType().GetProperty("SpellTable").GetValue(files,null);
            int count=0;
            int length=(int)retail.GetProperty("Length").GetValue(expected,null);
            for(int index=0;index<length;index++)
            {
                var entry=retail.GetProperty("Item").GetValue(expected,new object[]{index});
                int id=(int)entry.GetType().GetProperty("Id").GetValue(entry,null);
                var actual=table.GetType().GetMethod("GetById").Invoke(table,new object[]{id});
                if(actual==null)continue;
                foreach(string property in new[]{"Description","IconId","Mana","Generation","Speed","Type","Unknown3","Unknown4","Unknown5","Unknown6","Unknown7","Unknown8","Unknown9","Unknown10","CasterEffect","TargetEffect","SortKey","TargetMask","IsOffensive","IsDebuff","IsIrresistible","IsFastWindup"})
                    if(!object.Equals(entry.GetType().GetProperty(property).GetValue(entry,null),actual.GetType().GetProperty(property).GetValue(actual,null)))
                        throw new Exception("Spell differs from retail: "+id+" "+property);
                count++;
            }
            if(count<1000)throw new Exception("Missing spell comparison data");
            var components=files.GetType().GetProperty("ComponentTable").GetValue(files,null);
            var componentType=retail.Assembly.GetType("Decal.Filters.ComponentTable",true);
            var data=read.Invoke(null,new object[]{0x0e00000f});
            var original=Activator.CreateInstance(componentType,BindingFlags.Instance|BindingFlags.NonPublic,null,new object[]{data},null);
            int componentCount=(int)componentType.GetProperty("Length").GetValue(original,null);
            if(componentCount==0)throw new Exception("No retail component records.");
            for(int index=0;index<componentCount;index++)
            {
                var entry=componentType.GetProperty("Item").GetValue(original,new object[]{index});
                int id=(int)entry.GetType().GetProperty("Id").GetValue(entry,null);
                var actual=components.GetType().GetMethod("GetById").Invoke(components,new object[]{id});
                if(actual==null)throw new Exception("Missing component "+id);
                foreach(string property in new[]{"Name","IconId","SortKey","GestureId","GestureSpeed","Word","BurnRate","Type"})
                {
                    var left=entry.GetType().GetProperty(property).GetValue(entry,null);
                    var right=actual.GetType().GetProperty(property).GetValue(actual,null);
                    if(property=="Type")
                    {
                        if(left!=null)left=left.GetType().GetProperty("Id").GetValue(left,null);
                        if(right!=null)right=right.GetType().GetProperty("Id").GetValue(right,null);
                    }
                    if(!object.Equals(left,right))throw new Exception("Component differs from retail: "+id+" "+property+" "+left+" vs "+right);
                }
            }
            Console.WriteLine("COMPONENTS verified "+componentCount);
            Console.WriteLine("MAGSPELLS verified "+count);
        }
        else if(fields[1]=="activity")
        {
            var ev=itemTool.GetEvent("ActivityStateChanged");ev.AddEventHandler(null,Callback(ev.EventHandlerType,"Activity"));
            Console.WriteLine("MAGACTIVITY listening");
        }
        else if(fields[1]=="buy")Console.WriteLine("MAGBUY "+itemTool.GetMethod("BeginSellBuy").Invoke(null,new object[]{"",fields[2],int.Parse(fields[3])}));
        else if(fields[1]=="offline")
        {
            if(pc!=null||lastTank==null)throw new Exception("Offline vTank must disappear from PC after a live session");
            try{tank.GetMethod("FLootPluginQueryNeedsID").Invoke(lastTank,new object[]{51});throw new Exception("Offline vTank query was accepted");}
            catch(TargetInvocationException e){if(!(e.InnerException is InvalidOperationException)||!e.InnerException.Message.StartsWith("Start Virindi Tank"))throw;Console.WriteLine("MAGOFFLINE verified");}
        }
        return true;
    }
}

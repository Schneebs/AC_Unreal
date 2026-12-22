using System;
using System.Globalization;
using System.Linq;
using System.Collections.Generic;
using System.IO;
using Decal.Adapter;
using Decal.Adapter.Wrappers;

// Records on the private stdin pipe are ordered. BEGIN and ENTER bracket the
// initial inventory so LoginComplete handlers see a coherent character.
internal static class Snapshot
{
    static double Number(string s) { return double.Parse(s,CultureInfo.InvariantCulture); }
    // Original vTank maintains its own world and spell indices from EchoFilter.
    // Its public CharacterFilter.SpellBook alone does not populate the buff selector.
    internal static bool TracksWorld;
    internal static bool TracksFellows;
    static bool liveWire;
    static bool storageBatch;
    static readonly List<int> storageChanges=new List<int>();
    static readonly MemoryStream wireParts=new MemoryStream();
    static MessageStruct loginProperties,loginVectors,loginOptions;
    internal static readonly Dictionary<int,string> Fellows=new Dictionary<int,string>();
    internal static int Leader;
    internal static string GroupName;
    internal static bool Open,ShareXP,EvenShare;
    internal static void ResetGroup(){Fellows.Clear();Leader=0;GroupName="";Open=ShareXP=EvenShare=false;}
    static bool entered;
    static readonly Dictionary<int,Message> initialAssessments=new Dictionary<int,Message>();
    static readonly Dictionary<int,Message> packs=new Dictionary<int,Message>();
    static readonly Dictionary<int,MessageStruct> skillDetails=new Dictionary<int,MessageStruct>();
    // Keep the server receipt stamp so a repeated snapshot cannot extend a buff.
    static Dictionary<long,Aura> auras=new Dictionary<long,Aura>();
    sealed class Aura
    {
        internal string Record;
        internal MessageStruct Description;
        internal EnchantmentWrapper Effect;
    }
    static Message quote;
    static readonly List<MessageStruct> stock=new List<MessageStruct>();
    static readonly List<WorldObject> vendorObjects=new List<WorldObject>();
    internal static void Begin(){Legacy.TankGeometry.Reset();Legacy.TankCombat.Power=-1;entered=false;packs.Clear();auras.Clear();skillDetails.Clear();quote=null;stock.Clear();vendorObjects.Clear();initialAssessments.Clear();
        liveWire=false;storageBatch=false;storageChanges.Clear();wireParts.SetLength(0);ResetGroup();loginProperties=loginVectors=loginOptions=null;}
    static void Incoming(Message m)
    {
        if(liveWire)return; // Real network messages now drive EchoFilter. The projection still updates WorldFilter.
        MessageWire.EncodeSnapshot(m);
        CoreManager.Current.EchoFilter.Dispatch(m,true);
    }
    static void Join(int id,string name)
    {
        if(id==0)return;
        bool added=!Fellows.ContainsKey(id);
        if(added||!String.IsNullOrEmpty(name))Fellows[id]=name??"";
        if(added)CoreManager.Current.CharacterFilter.Fellow(id,(int)FellowshipEventType.Recruit);
    }
    static void Group(int leader,string name,bool open,bool share,bool even)
    {
        bool created=Leader==0;
        Leader=leader;GroupName=name??"";Open=open;ShareXP=share;EvenShare=even;
        if(created)CoreManager.Current.CharacterFilter.Fellow(leader,(int)FellowshipEventType.Create);
    }
    static void Leave(int id,FellowshipEventType type)
    {
        CoreManager.Current.CharacterFilter.Fellow(id,(int)type);
        Fellows.Remove(id);
        if(id==CoreManager.Current.CharacterFilter.Id || type==FellowshipEventType.Disband)ResetGroup();
    }
    static void Fellowship(Message message)
    {
        if(message.Type!=0xf7b0)return;
        switch(message.Value<int>("event"))
        {
            case 0x2be:
                var list=message.Struct("fellows");
                if(list==null || message["leader"]==null)break;
                // Decal's names predate ACE's FullUpdate layout. The words
                // following leader are ShareXP, EvenShare and Open, in that order.
                Group(message.Value<int>("leader"),message.Value<string>("name"),message.Value<int>("open")!=0,
                    message.Value<int>("unknown1")!=0,message.Value<int>("shareXP")!=0);
                var present=new HashSet<int>();
                for(int i=0;i<list.Count;++i)
                {
                    var row=list.Struct(i).Struct("fellow");
                    int id=row.Value<int>("fellow");
                    present.Add(id);Join(id,row.Value<string>("name"));
                }
                foreach(int gone in Fellows.Keys.Except(present).ToArray())Leave(gone,FellowshipEventType.Quit);
                break;
            case 0x2c0:
                var member=message.Struct("fellow");
                if(member!=null)Join(member.Value<int>("fellow"),member.Value<string>("name"));
                break;
            case 0xa3:Leave(message.Value<int>("fellow"),FellowshipEventType.Quit);break;
            case 0xa4:Leave(message.Value<int>("fellow"),FellowshipEventType.Dismiss);break;
            case 0x2bf:Leave(CoreManager.Current.CharacterFilter.Id,FellowshipEventType.Disband);break;
        }
    }
    static void Wire(string[] f)
    {
        var chunk=Convert.FromBase64String(f[3]);
        if(wireParts.Length+chunk.Length>4*1024*1024)throw new InvalidDataException("Oversized Decal message");
        wireParts.Write(chunk,0,chunk.Length);
        if(f[2]!="1")return;
        var bytes=wireParts.ToArray();wireParts.SetLength(0);
        if(!liveWire || bytes.Length<4)return;
        bool inbound=f[1]=="1";
        var message=MessageWire.Read(bytes,inbound);
        var character=CoreManager.Current.CharacterFilter;
        if(inbound && ((message.Type>=0x2cd && message.Type<=0x2d6) || (message.Type>=0x1d1 && message.Type<=0x1d8)))
            ApplyQuality(message);
        // ICharacterStatsEvents.StatusMessage forwards the server's error code and
        // optional substitution string before the client formats it for display.
        if(inbound && message.Type==0xf7b0 && message["type"]!=null)
        {
            int kind=message.Value<int>("event");
            if(kind==0x28a || kind==0x28b)
                character.NotifyStatus(message.Value<int>("type"),message["text"] as string??String.Empty);
        }
        if(entered && inbound && message.Type==0xf7b0 && message["spell"]!=null)
        {
            int kind=message.Value<int>("event"),spellId=message.Value<int>("spell");
            if(kind==0x2c1 && !character.Known.Contains(spellId))
            {character.Known.Add(spellId);character.SpellChanged(spellId,true);}
            else if(kind==0x1a8 && character.Known.Remove(spellId))character.SpellChanged(spellId,false);
        }
        if(entered && !inbound && message.Type==0xf7b1)
        {
            int action=message.Value<int>("action");
            if(action==5 && message["value"]!=null)character.OptionChanged(message.Value<int>("key"),message.Value<int>("value"));
            if((action==0x1e3||action==0x1e4) && message["spellbar"]!=null)
                character.EditBar(message.Value<int>("spellbar"),message.Value<int>("position"),message.Value<int>("spell"),action==0x1e3);
        }
        if(inbound && message.Type==0xf7b0 && message.Value<int>("event")==0x1c7)
            CoreManager.Current.CharacterFilter.Used();
        if(inbound)CoreManager.Current.WorldFilter.Trade(message);
        if(inbound && TracksFellows)Fellowship(message);
        if(!TracksWorld)return;
        CoreManager.Current.EchoFilter.Dispatch(message,inbound);
        if(inbound)CoreManager.Current.Process(message);
    }
    static void ApplyQuality(Message message)
    {
        var core=CoreManager.Current;
        var player=core.CharacterFilter;
        var world=core.WorldFilter;
        if(!(message["key"] is int key))return;
        if(message.Type==0x2cd || message.Type==0x1d1)
        {
            if(message.Type==0x1d1)player.Properties.Remove(key);
            else if(message["value"] is int value)player.Properties[key]=value;
            return;
        }
        if(!(message["object"] is int id))return;
        // Decal's dictionary describes ACE (key, GUID). UIQueueManager uses
        // (GUID, key). Resolve against known owners just as ACESession does.
        // Keep RawData and positional offsets intact for binary subscribers.
        if(message.Type==0x2d6 && key!=0 && (key==player.Id || world[key]!=null))
        {
            id=key;
            key=(int)message["object"];
            var owner=message.Layout[1];owner.Name="object";message.Layout[1]=owner;
            var property=message.Layout[2];property.Name="key";message.Layout[2]=property;
            message.Fields["object"]=id;message.Fields["key"]=key;
        }
        if(id==player.Id)
        {
            if(message.Type==0x1d2)player.Properties.Remove(key);
            else if(message.Type==0x2ce && message["value"] is int updated)player.Properties[key]=updated;
        }
        var item=world[id];
        if(item==null)return;
        switch(message.Type)
        {
            case 0x2ce:
                if(!(message["value"] is int number))break;
                if(key==18)item.Data[(int)LongValueKey.IconOutline]=number;
                if(key==107 || key==108)world.SetMana(item,(LongValueKey)key,number);
                else if(key!=10 && item.AppraisedInts!=null)item.AppraisedInts[key]=number;
                break;
            case 0x1d2:
                if(key==107 || key==108)world.RemoveMana(item,(LongValueKey)key);
                else if(key!=10)item.AppraisedInts?.Remove(key);
                break;
            case 0x2d2:
                if(message["value"] is int flag)item.Bools[key]=flag!=0;
                break;
            case 0x1d4:item.Bools.Remove(key);break;
            case 0x2d4:
                if(message["value"] is double d && !Double.IsNaN(d) && !Double.IsInfinity(d))item.Doubles[key]=d;
                break;
            case 0x1d6:item.Doubles.Remove(key);break;
            case 0x2d6:
                if(message["value"] is string s)item.Strings[key]=s;
                break;
            case 0x1d8:item.Strings.Remove(key);break;
        }
    }
    static Message Event(int code){return new Message {Type=0xf7b0,Fields={["event"]=code}};}
    static MessageStruct Sequence(IEnumerable<MessageStruct> entries)
    {
        return new MessageStruct {Rows=entries.ToArray()};
    }
    internal static void Enter()
    {
        entered=true;
        if(!TracksWorld)return;
        var core=CoreManager.Current;
        var character=core.CharacterFilter;
        var login=Event(0x13);
        login.Fields["character"]=character.Id;
        login.Fields["properties"]=loginProperties??new MessageStruct();
        var book=Sequence(character.Known.Select(id=>new MessageStruct {Fields={["spell"]=id}}));
        var vectors=loginVectors??new MessageStruct();
        login.Fields["vectors"]=vectors;
        login.Fields["options"]=loginOptions??new MessageStruct {Fields={["options"]=character.CharacterOptions}};
        vectors.Fields["flags"]=vectors.Value<int>("flags")|0x100;
        vectors.Fields["spellbookCount"]=book.Count;
        vectors.Fields["spellbook"]=book;
        if(auras.Count>0)
        {
            vectors.Fields["flags"]=vectors.Value<int>("flags")|0x200;
            var life=Sequence(auras.Values.Where(a=>(a.Description.Value<int>("flags")&0x4000)!=0)
                .Select(a=>new MessageStruct {Fields={["enchantment"]=a.Description}}));
            var creature=Sequence(auras.Values.Where(a=>(a.Description.Value<int>("flags")&0x4000)==0)
                .Select(a=>new MessageStruct {Fields={["enchantment"]=a.Description}}));
            vectors.Fields["enchantmentMask"]=(life.Count>0?1:0)|(creature.Count>0?2:0);
            vectors.Fields["lifeSpellCount"]=life.Count;vectors.Fields["lifeSpells"]=life;
            vectors.Fields["creatureSpellCount"]=creature.Count;vectors.Fields["creatureSpells"]=creature;
        }
        if(skillDetails.Count>0)
        {
            vectors.Fields["flags"]=vectors.Value<int>("flags")|2;
            vectors.Fields["skillCount"]=skillDetails.Count;
            vectors.Fields["skills"]=Sequence(skillDetails.Select(p=>new MessageStruct {Fields={["key"]=p.Key,["value"]=p.Value}}));
        }
        var owned=core.WorldFilter.GetByContainer(character.Id);
        var inventory=Sequence(owned.Where(o=>o.Values(LongValueKey.Wielder)==0).Select(o=>new MessageStruct {Fields={["item"]=o.Id,["type"]=o.ContainerType}}));
        if(packs.TryGetValue(character.Id,out var root))inventory=root.Struct("items");
        login.Fields["inventoryCount"]=inventory.Count;login.Fields["inventory"]=inventory;
        var equipped=Sequence(owned.Where(o=>o.Values(LongValueKey.Wielder)==character.Id).Select(o=>new MessageStruct {Fields={["item"]=o.Id,["slot"]=o.Values((LongValueKey)218103819)}}));
        login.Fields["equippedCount"]=equipped.Count;login.Fields["equipped"]=equipped;
        Incoming(login);
        foreach(var obj in core.WorldFilter.GetAll())CreateObject(obj);
        foreach(var entry in packs)if(entry.Key!=character.Id)Incoming(entry.Value);
        packs.Clear();
        foreach(var assessment in initialAssessments.Values)Incoming(assessment);
        initialAssessments.Clear();
    }
    static readonly (int Key,int Flag,string Field)[] GameInts={
        (218103812,2,"itemSlots"),(218103813,4,"packSlots"),(19,8,"value"),(218103843,0x10,"unknown10"),
        (218103820,0x40,"monarch"),(218103824,0x80,"iconHighlight"),(218103825,0x100,"ammunition"),
        (218103823,0x200,"wieldType"),(92,0x400,"uses"),(91,0x800,"usesLimit"),
        (218103814,0x1000,"stack"),(218103815,0x2000,"stackLimit"),(218103822,0x10000,"equipPossible"),
        (218103821,0x40000,"coverage"),(218103826,0x80000,"usableOn"),(95,0x100000,"unknown100000"),
        (5,0x200000,"burden"),(218103816,0x400000,"spell"),(133,0x800000,"unknown800000"),
        (218103827,0x2000000,"owner"),(218103846,0x8000000,"unknown8000000"),(218103828,0x10000000,"hookableOn"),
        (131,unchecked((int)0x80000000),"material")};
    static MessageStruct Game(WorldObject o)
    {
        // Placement can change after CreateObject (equip, stow, drop).
        int flags=o.GameDataFlags1&~0x2c000;
        if(o.Values(LongValueKey.Wielder)!=0)flags|=0x8000;
        else if(o.Container!=0)flags|=0x4000;
        if(o.Values(LongValueKey.WieldingSlot)!=0)flags|=0x20000;
        var game=new MessageStruct {Fields={
            ["name"]=o.Name,["namePlural"]=o.PluralName??"",["type"]=o.Type,["icon"]=o.Icon&0xffffff,
            ["category"]=o.Values((LongValueKey)218103834),["behavior"]=o.Behavior,
            ["container"]=(flags&0x4000)!=0?o.Container:0,["equipper"]=o.Values(LongValueKey.Wielder),
            ["equipActual"]=o.Values(LongValueKey.WieldingSlot),["approachDistance"]=o.UseRadius??0,["workmanship"]=o.Workmanship??0,
            ["iconOverlay"]=o.Values((LongValueKey)218103849)&0xffffff,["iconUnderlay"]=o.Values((LongValueKey)218103850)&0xffffff,
            ["flags2"]=o.Values(LongValueKey.CreateFlags2),["cooldownId"]=o.Values((LongValueKey)280),["cooldown_unk5"]=o.PetOwner}};
        foreach(var p in GameInts)
            if(o.Data.TryGetValue(p.Key,out var value)){flags|=p.Flag;game.Fields[p.Field]=value;}
        game.Fields["flags1"]=flags;
        uint hooks=unchecked((uint)o.Values((LongValueKey)218103829));
        game.Fields["hookTypeUnknown"]=(ushort)hooks;game.Fields["hookType"]=(ushort)(hooks>>16);
        ulong cooldown=unchecked((ulong)BitConverter.DoubleToInt64Bits(o.CooldownDuration));
        game.Fields["cooldown_unk2"]=(uint)cooldown;game.Fields["cooldown_unk3"]=(ushort)(cooldown>>32);game.Fields["cooldown_unk4"]=(ushort)(cooldown>>48);
        return game;
    }
    static void CreateObject(WorldObject o)
    {
        var game=Game(o);
        var position=Position(o);
        Incoming(new Message {Type=0xf745,Fields={["object"]=o.Id,["game"]=game,["model"]=o.Model,["physics"]=new MessageStruct {Fields={["flags"]=o.PhysicsDataFlags,["unknown"]=o.PhysicsState??0,["position"]=position}}}});
    }
    static readonly string[] CreatureProfile={"flags1","health","healthMax","strength","endurance","quickness","coordination","focus","self","stamina","mana","staminaMax","manaMax","attrHighlight","attrColor"};
    static readonly string[] WeaponProfile={"weapType","weapSpeed","weapSkill","weapDamage","weapVariance","weapModifier","weapPower","weapAttack"};
    static readonly string[] ArmorProfile={"protSlashing","protPiercing","protBludgeoning","protCold","protFire","protAcid","protNether","protLightning"};
    // WorldObject's synthesized DoubleValueKey order differs from the armor profile wire order.
    static readonly int[] ArmorKeyOrder={0,1,2,5,7,4,3};
    static void Assessment(WorldObject item,string[] fields)
    {
        var report=Event(0xc9);
        report.Fields["object"]=item.Id;report.Fields["success"]=1;
        int flags=0;
        var groups=new Dictionary<char,List<MessageStruct>>();
        for(int i=2;i+1<fields.Length;i+=2)
        {
            char kind=fields[i][0];
            int key=int.Parse(fields[i].Substring(1));
            object value;
            switch(kind)
            {
                case 'I':
                    // Decal's synthesized header/weapon keys are not retail integer qualities.
                    if(key>=218103808)continue;
                    value=int.Parse(fields[i+1],CultureInfo.InvariantCulture);break;
                case 'B':value=item.Bools[key]?1:0;break;
                case 'D':value=item.Doubles[key];break;
                case 'S':value=item.Strings[key];break;
                case 'R':value=int.Parse(fields[i+1],CultureInfo.InvariantCulture);break;
                case 'Q':value=unchecked((long)ulong.Parse(fields[i+1],CultureInfo.InvariantCulture));break;
                case 'C':case 'W':case 'H':
                    var values=fields[i+1].Split(':');
                    string[] names=kind=='C'?CreatureProfile:kind=='W'?WeaponProfile:ArmorProfile;
                    for(int j=0;j<names.Length;j++)report.Fields[names[j]]=Number(values[j]);
                    flags|=kind=='C'?0x100:kind=='W'?0x20:0x80;
                    continue;
                case 'P':case 'A':value=int.Parse(fields[i+1]);break;
                default:continue;
            }
            bool spell=kind=='P'||kind=='A';
            var row=spell?new MessageStruct {Fields={["spell"]=value,["flags"]=kind=='A'?0x8000:0}}:
                new MessageStruct {Fields={["key"]=key,["value"]=value}};
            if(spell)kind='P';
            if(!groups.TryGetValue(kind,out var rows))groups[kind]=rows=new List<MessageStruct>();
            rows.Add(row);
        }
        foreach(var group in groups)
        {
            string name;
            switch(group.Key)
            {
                case 'I':name="dword";flags|=1;break;
                case 'B':name="boolean";flags|=2;break;
                case 'D':name="double";flags|=4;break;
                case 'S':name="string";flags|=8;break;
                case 'R':name="resource";flags|=0x1000;break;
                case 'Q':name="qword";flags|=0x2000;break;
                default:name="spell";flags|=16;break;
            }
            report.Fields[name+"Count"]=group.Value.Count;report.Fields[name+"s"]=Sequence(group.Value);
        }
        report.Fields["flags"]=flags;
        if(entered)Incoming(report);else initialAssessments[item.Id]=report;
    }
    static void ReadAuras(string[] fields,CharacterFilter player)
    {
        double now=Number(fields[1]);
        var current=new Dictionary<long,Aura>();
        player.Enchantments.Values.Clear();
        for(int i=2;i<fields.Length;i++)
        {
            var data=fields[i].Split(':');
            int id=int.Parse(data[0]),layer=int.Parse(data[1]);
            long key=((long)(uint)id<<32)|(uint)layer;
            if(!auras.TryGetValue(key,out var aura)||aura.Record!=fields[i])
            {
                double age=Number(data[5])-Math.Max(0,now-Number(data[6]));
                double duration=Number(data[4]);
                var effect=new EnchantmentWrapper {SpellId=id,Layer=layer,Family=int.Parse(data[2]),Duration=duration,
                    RemainingAtReceipt=duration+age,AffectedMask=int.Parse(data[8]),Affected=int.Parse(data[9]),Adjustment=Number(data[10])};
                aura=new Aura {Record=fields[i],Effect=effect,Description=new MessageStruct {Fields={
                    ["spell"]=unchecked((short)id),["layer"]=unchecked((short)layer),["family"]=unchecked((short)int.Parse(data[2])),
                    ["difficulty"]=int.Parse(data[3]),["duration"]=Number(data[4]),["elapsedTime"]=age,
                    ["caster"]=int.Parse(data[7]),["flags"]=int.Parse(data[8]),["key"]=int.Parse(data[9]),["value"]=Number(data[10])}}};
            }
            current[key]=aura;
            player.Enchantments.Values[i-2]=aura.Effect;
        }
        if(entered)
        {
            foreach(var old in auras)
            {
                if(current.ContainsKey(old.Key))continue;
                var remove=Event(0x2c3);
                remove.Fields["spell"]=old.Value.Description["spell"];remove.Fields["layer"]=old.Value.Description["layer"];
                Incoming(remove);
                player.AuraChanged(old.Value.Effect,AddRemoveEventType.Delete);
            }
            foreach(var next in current)
            {
                if(auras.TryGetValue(next.Key,out var old)&&old==next.Value)continue;
                var update=Event(0x2c2);update.Fields["enchantment"]=next.Value.Description;Incoming(update);
                player.AuraChanged(next.Value.Effect,AddRemoveEventType.Add);
            }
        }
        auras=current;
    }
    static MessageStruct Position(WorldObject o)
    {
        var position=new MessageStruct {Fields={["landcell"]=o.Values((LongValueKey)218103811),["x"]=o.Raw.X,["y"]=o.Raw.Y,["z"]=o.Raw.Z}};
        if(o.Rotation!=null)
        {
            position.Fields["wQuat"]=o.Rotation.W;
            position.Fields["xQuat"]=o.Rotation.X;
            position.Fields["yQuat"]=o.Rotation.Y;
            position.Fields["zQuat"]=o.Rotation.Z;
        }
        return position;
    }
    static Vector4Object Rotation(string[] f,int i)=>new Vector4Object(Number(f[i]),Number(f[i+1]),Number(f[i+2]),Number(f[i+3]));
    internal static void Apply(string[] f)
    {
        var core=CoreManager.Current;
        var player=core.CharacterFilter;
        var hooks=core.Actions;
        switch(f[0])
        {
            case "ROSTER":player.LoadRoster(f,1,2);break;
            case "PROPERTIES":
                loginProperties=MessageWire.ReadType("CharacterPropertyData",Convert.FromBase64String(f[1]));
                player.Properties.Clear();
                var ints=loginProperties.Struct("dwords");
                if(ints!=null)
                    for(int i=0;i<ints.Count;i++)
                    {
                        var entry=ints.Struct(i);
                        player.Properties[entry.Value<int>("key")]=entry.Value<int>("value");
                    }
                break;
            case "LOGINVECTORS":loginVectors=MessageWire.ReadType("CharacterVectorData",Convert.FromBase64String(f[1]));break;
            case "LOGINOPTIONS":
                loginOptions=MessageWire.ReadType("CharacterOptionData",Convert.FromBase64String(f[1]));
                player.LoadBars(loginOptions);
                break;
            case "WIREON":liveWire=true;break;
            case "STORAGEBEGIN":storageBatch=liveWire&&TracksWorld;break;
            case "STORAGEEND":
                storageBatch=false;
                foreach(int changedId in storageChanges)core.WorldFilter.StorageChanged(changedId);
                storageChanges.Clear();
                break;
            case "WIRE":Wire(f);break;
            case "GROUP":
                int leader=int.Parse(f[1]);
                if(leader!=0)Group(leader,f.Length>3?DecalHost.Decode(f[3]):"",f.Length>4&&f[4]=="1",f.Length>5&&f[5]=="1",f.Length>6&&f[6]=="1");
                else ResetGroup();
                if(f[2]=="1" && TracksWorld)
                {
                    // Replay the already-open panel for a DLL activated mid-session.
                    var writer=new BinaryWriter(new MemoryStream());
                    writer.Write(0xf7b1);writer.Write(0);writer.Write(0xa6);writer.Write(1);
                    core.EchoFilter.Dispatch(MessageWire.Read(((MemoryStream)writer.BaseStream).ToArray(),false),false);
                }
                break;
            case "FELLOW":
                int fellowId=int.Parse(f[1]);Join(fellowId,f.Length>10?DecalHost.Decode(f[10]):"");
                if(f[11]=="1" && TracksWorld)
                {
                    var fellow=new MessageStruct {Fields={["fellow"]=fellowId,["name"]=DecalHost.Decode(f[10])}};
                    string[] names={"level","maxHealth","maxStam","maxMana","curHealth","curStam","curMana","shareLoot"};
                    for(int j=0;j<names.Length;++j)fellow.Fields[names[j]]=int.Parse(f[2+j]);
                    var update=Event(0x2c0);update.Fields["fellow"]=fellow;update.Fields["character"]=player.Id;Incoming(update);
                }
                break;
            case "PORTAL":
                if(f[1]=="1")Companion.ResetMovement();
                Legacy.TankGeometry.Reset();player.Portal(f[1]=="1");break;
            case "HEALTH":
                var health=Event(0x1c0);
                health.Fields["object"]=int.Parse(f[1]);
                health.Fields["health"]=(float)Number(f[2]);
                Incoming(health);
                break;
            case "CAST": player.Cast(int.Parse(f[1]),int.Parse(f[2]));break;
            case "DEATH": player.Died(DecalHost.Decode(f[1]));break;
            case "CELL":
                var files=(Decal.Filters.FileService)core.FileService;
                files.CellId=int.Parse(f[1]);files.CellData=Convert.FromBase64String(f[2]);
                break;
            case "STATE":
                hooks.Landcell=int.Parse(f[1]);
                hooks.LocationX=Number(f[2]); hooks.LocationY=Number(f[3]); hooks.LocationZ=Number(f[4]);
                hooks.Heading=Number(f[5]); core.Selection(int.Parse(f[6]));
                hooks.CombatMode=(CombatState)int.Parse(f[7]); player.Level=int.Parse(f[8]);
                for(int i=1;i<=9;i++)
                {
                    int prior,value=int.Parse(f[8+i]);
                    bool changed=hooks.Vital.Values.TryGetValue(i,out prior) && value!=prior;
                    hooks.Vital.Values[i]=value;
                    if(changed && player.InWorld && (i==2||i==4||i==6))player.Changed(i,value);
                }
                for(int i=1;i<=12;i++)hooks.Attribute.Values[i]=int.Parse(f[17+i]);
                if(f.Length>40)player.XPToNextLevel=long.Parse(f[40],CultureInfo.InvariantCulture);
                if(f.Length>30)player.TotalXP=long.Parse(f[30],CultureInfo.InvariantCulture);
                if(f.Length>36)player.Age=int.Parse(f[36],CultureInfo.InvariantCulture);
                player.Rank=f.Length>37?int.Parse(f[37],CultureInfo.InvariantCulture):0;
                int options=f.Length>38?unchecked((int)uint.Parse(f[38],CultureInfo.InvariantCulture)):0;
                int flags=f.Length>41?unchecked((int)uint.Parse(f[41],CultureInfo.InvariantCulture)):
                    loginOptions?["optionFlags"]!=null?loginOptions.Value<int>("optionFlags"):options;
                player.Options(options,flags);
                hooks.ChatState=f.Length>39 && f[39]=="1";
                if(f.Length>31)core.Container(int.Parse(f[31]));
                if(f.Length>33)hooks.VendorId=int.Parse(f[33]);
                hooks.BusyState=f.Length>34?int.Parse(f[34]):0;
                hooks.BusyStateId=f.Length>35?int.Parse(f[35]):0;
                if(f.Length>32 && long.TryParse(f[32],out var luminance) && player.Luminance!=luminance)
                {
                    player.Luminance=luminance;
                    var msg=new Message {Type=0x02cf};
                    msg.Fields["key"]=6;msg.Fields["value"]=luminance;
                    if(!liveWire)core.Process(msg);
                }
                break;
            case "CHARINFO":player.Details(f);break;
            case "CHARCLASS":player.ClassTemplate=DecalHost.Decode(f[1]);break;
            case "SHORTCUTS":player.ReadShortcuts(f.Skip(1).Select(int.Parse).ToArray());break;
            case "ALLEGIANCE":player.ReadAllegiance(f);break;
            case "POPULATION":player.ServerPopulation=int.Parse(f[1]);break;
            case "ATTRIBUTE":
                var attribute=(CharFilterAttributeType)int.Parse(f[1]);
                var nextAttribute=new AttributeInfoWrapper {Base=int.Parse(f[2]),Buffed=int.Parse(f[3]),Creation=int.Parse(f[4]),Exp=int.Parse(f[5]),Name=attribute.ToString()};
                player.Attributes.Values.TryGetValue(attribute,out var oldAttribute);
                player.Attributes.Values[attribute]=nextAttribute;
                player.EffectiveAttribute.Values[attribute]=nextAttribute.Buffed;
                if(f.Length>6)hooks.AttributeClicks.Values[(int)attribute]=hooks.AttributeClicks.Values[(int)attribute+6]=int.Parse(f[6]);
                if(oldAttribute!=null && (oldAttribute.Base!=nextAttribute.Base || oldAttribute.Buffed!=nextAttribute.Buffed ||
                    oldAttribute.Creation!=nextAttribute.Creation || oldAttribute.Exp!=nextAttribute.Exp))
                    player.Modified(PlayerModifyEventType.Attribute,(int)attribute);
                break;
            case "VITALDETAIL":
                var vital=(CharFilterVitalType)int.Parse(f[1]);
                var nextVital=new SkillInfoWrapper {Base=int.Parse(f[2]),Current=int.Parse(f[3]),Buffed=int.Parse(f[4]),Increment=int.Parse(f[5]),XP=int.Parse(f[6]),Name=vital.ToString()};
                player.Vitals.Values.TryGetValue(vital,out var oldVital);
                player.Vitals.Values[vital]=nextVital;
                hooks.VitalClicks.Values[(int)vital]=hooks.VitalClicks.Values[(int)vital-1]=hooks.VitalClicks.Values[6+(int)vital/2]=nextVital.Increment;
                if(oldVital!=null && (oldVital.Base!=nextVital.Base || oldVital.Current!=nextVital.Current || oldVital.Buffed!=nextVital.Buffed ||
                    oldVital.Increment!=nextVital.Increment || oldVital.XP!=nextVital.XP))player.Modified(PlayerModifyEventType.Vital,(int)vital);
                break;
            case "SKILL":
                int id=int.Parse(f[1]),training=int.Parse(f[2]),current=int.Parse(f[3]);
                string name=DecalHost.Decode(f[5]);
                hooks.Skill.Values[id]=current;
                hooks.SkillTrainLevel.Values[id]=training;
                var nextSkill=new SkillInfoWrapper {Buffed=current,Current=current,Base=int.Parse(f[4]),Training=(TrainingType)training,Name=name,Increment=f.Length>6?int.Parse(f[6]):0,XP=f.Length>7?int.Parse(f[7]):0};
                player.Skills.Values.TryGetValue((CharFilterSkillType)id,out var oldSkill);
                player.Skills.Values[(CharFilterSkillType)id]=nextSkill;
                player.EffectiveSkill.Values[(CharFilterSkillType)id]=current;
                player.Underlying.Skills[id]=new Decal.Interop.Filters.SkillInfo {
                    Base=int.Parse(f[4]),Buffed=current,Name=name,Training=(Decal.Interop.Filters.eTrainingType)training };
                var skills=((Decal.Filters.FileService)core.FileService).SkillTable;
                if(skills.GetById(id)==null)skills.Rows.Add(new Decal.Filters.Skill {Id=id,Name=name,Description=""});
                if(TracksWorld && f.Length>=9)
                {
                    int raised=int.Parse(f[6]),xp=int.Parse(f[7]),bonus=int.Parse(f[8]);
                    if(!skillDetails.TryGetValue(id,out var prev)||prev.Value<int>("raised")!=raised||
                        prev.Value<int>("state")!=training||prev.Value<int>("xp")!=xp||prev.Value<int>("bonus")!=bonus)
                    {
                        var detail=new MessageStruct {Fields={["raised"]=raised,["state"]=training,["xp"]=xp,["bonus"]=bonus}};
                        skillDetails[id]=detail;
                        if(entered)Incoming(new Message {Type=0x2dd,Fields={["key"]=id,["value"]=detail}});
                    }
                }
                hooks.SkillTotalXP.Values[id]=nextSkill.XP;
                hooks.SkillClicks.Values[id]=nextSkill.Increment;
                // Retail's first defined base index is BaseMeleeDefense (56).
                if(id>=6)
                {
                    hooks.Skill.Values[id+50]=nextSkill.Base;
                    hooks.SkillTrainLevel.Values[id+50]=training;
                    hooks.SkillTotalXP.Values[id+50]=nextSkill.XP;
                    hooks.SkillClicks.Values[id+50]=nextSkill.Increment;
                }
                if(oldSkill!=null && (oldSkill.Current!=current || oldSkill.Base!=nextSkill.Base || oldSkill.Training!=nextSkill.Training ||
                    oldSkill.XP!=nextSkill.XP || oldSkill.Increment!=nextSkill.Increment))player.Modified(PlayerModifyEventType.Skill,id);
                break;
            case "BOOK":
                // Once streaming, only the ordered learn/forget messages may change the book.
                // A periodic snapshot can already include later messages still queued for the host.
                if(entered && liveWire)break;
                var book=f.Skip(1).Select(int.Parse).Distinct().ToArray();
                var previousBook=player.Known.ToArray();
                player.Known.Clear();player.Known.AddRange(book);
                if(entered)
                {
                    foreach(int spell in previousBook.Except(book))
                    {
                        player.SpellChanged(spell,false);
                        if(TracksWorld){var removedSpell=Event(0x1a8);removedSpell.Fields["spell"]=spell;Incoming(removedSpell);}
                    }
                    foreach(int spell in book.Except(previousBook))
                    {
                        player.SpellChanged(spell,true);
                        if(TracksWorld){var added=Event(0x2c1);added.Fields["spell"]=spell;Incoming(added);}
                    }
                }
                break;
            case "LOOTCLOSE":
                int closed=int.Parse(f[1]);
                packs.Remove(closed);
                if(hooks.GameContainer==closed)core.Container(0);
                if(entered&&TracksWorld)
                {
                    var close=Event(0x52);close.Fields["object"]=closed;Incoming(close);
                }
                break;
            case "LOOTOPEN":
            case "PACKLIST":
                int packId=int.Parse(f[1]);
                if(f[0]=="LOOTOPEN")core.Container(packId);
                var contents=Sequence(f.Skip(2).Select(record=>{
                    var pair=record.Split(':');
                    return new MessageStruct {Fields={["item"]=int.Parse(pair[0]),["type"]=int.Parse(pair[1])}};
                }));
                var pack=Event(0x196);pack.Fields["container"]=packId;
                pack.Fields["itemCount"]=contents.Count;pack.Fields["items"]=contents;
                if(!entered)packs[packId]=pack;
                else if(TracksWorld&&packId!=player.Id)Incoming(pack);
                break;
            case "AURAS":ReadAuras(f,player);break;
            case "IDFAIL":
                var failure=Event(0xc9);failure.Fields["success"]=0;failure.Fields["object"]=int.Parse(f[1]);
                if(entered&&TracksWorld)Incoming(failure);break;
            case "ENCHANT":
                player.Enchantments.Values.Clear();
                for(int i=1;i<f.Length;i++)player.Enchantments.Values[i-1]=new EnchantmentWrapper { SpellId=int.Parse(f[i]) };
                break;
            case "IDCOMPLETE":
                if(entered)core.IDQueue.IdentResponse(int.Parse(f[1]),f[2]=="1");
                break;
            case "IDENT":
                var item=core.WorldFilter[int.Parse(f[1])]??core.WorldFilter.OpenVendor?[int.Parse(f[1])];
                if(item==null)break;
                int? appraisalTime=null;
                item.Spells.Clear();item.ActiveSpells.Clear();item.Strings.Clear();item.Doubles.Clear();item.Bools.Clear();
                item.Data.Remove((int)LongValueKey.CurrentMana);item.Data.Remove((int)LongValueKey.MaximumMana);
                if(item.AppraisedInts==null)item.AppraisedInts=new Dictionary<int,int>();else item.AppraisedInts.Clear();
                for(int i=2;i+1<f.Length;i+=2)
                {
                    int key=int.Parse(f[i].Substring(1));
                    switch(f[i][0])
                    {
                        case 'T':appraisalTime=int.Parse(f[i+1]);break;
                        case 'I':item.AppraisedInts[key]=int.Parse(f[i+1]);break;
                        case 'D':item.Doubles[key]=Number(f[i+1]);break;
                        case 'S':item.Strings[key]=DecalHost.Decode(f[i+1]);break;
                        case 'P':item.Spells.Add(int.Parse(f[i+1]));break;
                        case 'A':item.ActiveSpells.Add(int.Parse(f[i+1]));break;
                        case 'B':item.Bools[key]=f[i+1]=="1";break;
                        case 'H':
                            var armor=f[i+1].Split(':');
                            for(int index=0;index<ArmorKeyOrder.Length;index++)item.Doubles[167772160+index]=Number(armor[ArmorKeyOrder[index]]);
                            break;
                        case 'W':
                            var weapon=f[i+1].Split(':');
                            item.Doubles[167772171]=Number(weapon[4]);
                            item.Doubles[167772172]=Number(weapon[7]);
                            item.Doubles[167772173]=Number(weapon[6]);
                            item.Doubles[167772174]=Number(weapon[5]);
                            break;
                    }
                }
                item.AppraisedInts[(int)LongValueKey.SpellCount]=item.SpellCount;
                item.AppraisedInts[(int)LongValueKey.ActiveSpellCount]=item.ActiveSpellCount;
                core.WorldFilter.Identified(item,appraisalTime);
                if(TracksWorld)Assessment(item,f);
                break;
            case "VENDOR":
                stock.Clear();vendorObjects.Clear();quote=null;core.WorldFilter.OpenVendor=null;
                hooks.VendorId=int.Parse(f[1]);
                if(hooks.VendorId!=0)
                {
                    quote=Event(0x62);
                    quote.Fields["merchant"]=hooks.VendorId;
                    quote.Fields["buyCategories"]=int.Parse(f[2]);quote.Fields["unknown1"]=int.Parse(f[3]);
                    quote.Fields["buyValue"]=int.Parse(f[4]);quote.Fields["unknown2"]=int.Parse(f[5]);
                    quote.Fields["buyRate"]=Number(f[6]);quote.Fields["sellRate"]=Number(f[7]);
                }
                break;
            case "ENDVENDOR":
                if(quote!=null)
                {
                    quote.Fields["itemCount"]=stock.Count;quote.Fields["items"]=Sequence(stock);
                    var merchandise=vendorObjects.Select(stockItem=>core.WorldFilter[stockItem.Id]??stockItem);
                    core.WorldFilter.OpenVendor=new Vendor(merchandise) {MerchantId=hooks.VendorId,Categories=quote.Value<int>("buyCategories"),MaxValue=quote.Value<int>("buyValue"),BuyRate=quote.Value<float>("buyRate"),SellRate=quote.Value<float>("sellRate")};
                    Incoming(quote);quote=null;stock.Clear();core.WorldFilter.VendorReady();
                }
                break;
            case "PHYSICS":
                var physicsObject=core.WorldFilter[int.Parse(f[1])];
                if(physicsObject!=null)physicsObject.PhysicsState=int.Parse(f[2]);
                break;
            case "OBJSTRING":
                var changedObject=core.WorldFilter[int.Parse(f[1])];
                if(changedObject!=null)
                {
                    int property=int.Parse(f[2]);
                    if(f[3]=="0")changedObject.Strings.Remove(property);
                    else changedObject.Strings[property]=f.Length>4?DecalHost.Decode(f[4]):String.Empty;
                }
                break;
            case "POSITION":
                var moving=core.WorldFilter[int.Parse(f[1])];
                if(moving!=null)
                {
                    moving.Data[218103811]=int.Parse(f[2]);
                    moving.Point=new CoordsObject(Number(f[3]),Number(f[4]));
                    moving.Raw=new Vector3Object {X=Number(f[5]),Y=Number(f[6]),Z=Number(f[7])};
                    moving.Rotation=f.Length>=12?Rotation(f,8):null;
                    core.WorldFilter.Moved(moving);
                    if(TracksWorld&&entered)Incoming(new Message {Type=0xf748,Fields={["object"]=moving.Id,["position"]=Position(moving)}});
                }
                break;
            case "STOCK":
            case "OBJECT":
                var o=new WorldObject { Id=int.Parse(f[1]),Name=DecalHost.Decode(f[2]),ObjectClass=(ObjectClass)int.Parse(f[3]),
                    Container=int.Parse(f[4]),Icon=int.Parse(f[5]),Point=new CoordsObject(Number(f[6]),Number(f[7])),
                    Raw=new Vector3Object {X=Number(f[8]),Y=Number(f[9]),Z=Number(f[10])} };
                for(int i=11;i+1<f.Length;i+=2)
                {
                    if(f[i]=="DESC" && i+3<f.Length)
                    {
                        o.GameDataFlags1=int.Parse(f[i+1]);o.PhysicsDataFlags=int.Parse(f[i+2]);o.Behavior=int.Parse(f[i+3]);
                        o.Data[(int)LongValueKey.CreateFlags1]=o.GameDataFlags1;
                        o.Data[(int)LongValueKey.PhysicsDataFlags]=o.PhysicsDataFlags;
                        o.Data[(int)LongValueKey.Behavior]=o.Behavior;
                        i+=2;
                    }
                    else if(f[i]=="ROT" && i+4<f.Length){o.Rotation=Rotation(f,i+1);i+=3;}
                    else if(f[i]=="RADIUS")o.UseRadius=Number(f[i+1]);
                    else if(f[i]=="HEIGHT")o.Height=(float)Number(f[i+1]);
                    else if(f[i]=="REMOVED")
                    {
                        if(f[i+1]=="107")o.RemovedMana=true;
                        if(f[i+1]=="108")o.RemovedMaxMana=true;
                    }
                    else if(f[i]=="WORK")o.Workmanship=Number(f[i+1]);
                    else if(f[i]=="PLURAL")o.PluralName=DecalHost.Decode(f[i+1]);
                    else if(f[i]=="COOLDOWN")o.CooldownDuration=Number(f[i+1]);
                    else if(f[i]=="PETOWNER")o.PetOwner=int.Parse(f[i+1]);
                    else if(f[i]=="MODEL")o.Model=MessageWire.ReadType("ModelData",Convert.FromBase64String(f[i+1]));
                    else if(f[i]=="PHYSICS")o.PhysicsState=int.Parse(f[i+1]);
                    else o.Data[int.Parse(f[i])]=int.Parse(f[i+1]);
                }
                if(f[0]=="STOCK")
                {
                    vendorObjects.Add(o);
                    if(quote!=null)stock.Add(new MessageStruct {Fields={["object"]=o.Id,["count"]=int.Parse(f[f.Length-1]),["game"]=Game(o)}});
                    break;
                }
                var existing=core.WorldFilter[o.Id];
                bool create=existing==null;
                bool moved=!create&&!existing.SamePlacement(o);
                bool positionChanged=!create && (existing.Raw!=o.Raw||!Equals(existing.Rotation,o.Rotation)||existing.Values((LongValueKey)218103811)!=o.Values((LongValueKey)218103811));
                bool resized=!create&&existing.Values(LongValueKey.StackCount)!=o.Values(LongValueKey.StackCount);
                bool outlineChanged=!create&&existing.Values(LongValueKey.IconOutline)!=o.Values(LongValueKey.IconOutline);
                if(moved&&storageChanges.Remove(o.Id))core.WorldFilter.StorageChanged(o.Id);
                core.WorldFilter.Update(o);
                if(TracksWorld&&entered)
                {
                    if(create)CreateObject(o);
                    else
                    {
                        if(positionChanged)Incoming(new Message {Type=0xf748,Fields={["object"]=o.Id,["position"]=Position(o)}});
                        if(moved)
                        {
                            bool equipped=o.Values(LongValueKey.Wielder)==player.Id;
                            var move=Event(equipped?0x23:0x22);
                            move.Fields["item"]=o.Id;
                            move.Fields["slot"]=o.Values((LongValueKey)(equipped?218103819:218103817));
                            if(!equipped){move.Fields["container"]=o.Container;move.Fields["type"]=o.ContainerType;}
                            Incoming(move);
                        }
                        if(resized)Incoming(new Message {Type=0x197,Fields={["item"]=o.Id,["count"]=o.Values(LongValueKey.StackCount),["value"]=o.Values((LongValueKey)19)}});
                        if(outlineChanged)Incoming(new Message {Type=0x2ce,Fields={["object"]=o.Id,["key"]=18,["value"]=o.Values(LongValueKey.IconOutline)}});
                    }
                }
                if(moved)
                {
                    if(storageBatch)storageChanges.Add(o.Id);
                    else core.WorldFilter.StorageChanged(o.Id);
                }
                break;
            case "REMOVE":
                int removed=int.Parse(f[1]);
                if(storageChanges.Remove(removed))core.WorldFilter.StorageChanged(removed);
                core.WorldFilter.Remove(removed);
                initialAssessments.Remove(removed);packs.Remove(removed);
                if(TracksWorld&&entered)Incoming(new Message {Type=0xf747,Fields={["object"]=removed}});
                core.Removed(removed);
                break;
        }
    }
}

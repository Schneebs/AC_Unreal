using System;
using Microsoft.Win32;
using Decal.Adapter;
using Decal.Adapter.Wrappers;
using VirindiViewService;
using VirindiViewService.HudBar;

public class OtherEntry : PluginBase
{
    protected override void Startup() { throw new Exception("Wrong registered class"); }
    protected override void Shutdown() {}
}

public class RegisteredFilter : FilterBase
{
    protected override void Shutdown() {}
    protected override void Startup()
    {
        ServerDispatch+=(sender,e)=>{if(e.Message.Type==0x12345678)Core.Actions.AddChatText("registered filter received packet",3);};
        Core.RegionChange3D+=(sender,e)=>{if(e.Rect==Core.Actions.Region3D && e.Rect.Width==1100)Core.Actions.AddChatText("filter viewport",3);};
        var player=Core.CharacterFilter;
        player.ActionComplete+=(sender,e)=>Core.Actions.AddChatText("action complete",3);
        player.ChangeExperience+=(sender,e)=>Core.Actions.AddChatText(e.Type+" XP "+e.Amount,3);
        player.ChangeShortcut+=(sender,e)=>Core.Actions.AddChatText(e.Type+" shortcut "+e.Slot+" "+e.ObjectId+" now "+player.Shortcut(e.Slot),3);
        player.ChangePlayer+=(sender,e)=>Core.Actions.AddChatText("changed "+e.Type+" "+e.Stat,3);
        player.LoginComplete+=(sender,e)=>{
            if(player.LoginStatus==3 && player.ClassTemplate=="Warrior" && player.IsSpellKnown(27) && !player.IsSpellKnown(28) &&
                player.Shortcut(0)==-123 && player.Shortcut(18)==0 && Host.Actions.SkillTotalXP[SkillType.BaseLifeMagic]==54321 &&
                player.EffectiveAttribute[CharFilterAttributeType.Strength]==220 && player.EffectiveSkill[CharFilterSkillType.LifeMagic]==350 &&
                Host.Actions.SkillClicks[SkillType.BaseLifeMagic]==20 && Host.Actions.AttributeClicks[AttributeType.BaseStrength]==10 &&
                Host.Actions.VitalClicks[VitalType.BaseHealth]==75)
                Core.Actions.AddChatText("filter login snapshot",3);
            using(var items=Core.WorldFilter.GetAll())
            {
                items.SetFilter(new ByContainerFilter(43));
                items.SetFilter(new ByObjectClassFilter(ObjectClass.MeleeWeapon));
                if(items.Count==1 && items.First.Id==51 && items.First.ObjectClass.ToString()=="MeleeWeapon")
                    Core.Actions.AddChatText("filter inventory selection",3);
            }
        };
    }
}

public class RegisteredEntry : PluginBase
{
    int hud;
    HudView view;
    protected override void Startup()
    {
        using(var root=Registry.LocalMachine.OpenSubKey(@"Software\Decal\Plugins"))
        using(var plugin=root.OpenSubKey("{11111111-1111-1111-1111-111111111111}"))
        {
            if(root.GetSubKeyNames().Length!=1 || (string)plugin.GetValue("Object")!="RegisteredEntry" ||
                (int)plugin.GetValue("Enabled")!=0)throw new Exception("Wrong catalog contents");
        }
        view=new HudView("Fixture view",240,80,new ACImage(8064));
        var bar=Service.HudBarInstance;
        hud=bar.AddHud(new sHudInfo {EntryName="Fixture HUD",icon=new ACImage(8065)});
        bar.Clicked+=Click;
        if(Host.GetKeyboardMapping("MovementStrafeLeft")==74 && Host.Actions.RegionWindow.Width==1280 &&
            Host.Actions.Region3D==new System.Drawing.Rectangle(12,30,950,600))
            Host.Actions.AddChatText("initial keymap and client rectangles",3);
        RegionChange3D+=Resized;
        Core.CharacterFilter.ChangeFellowship+=Fellow;
        Core.EchoFilter.ClientDispatch+=ReadClient;
        Core.EchoFilter.ServerDispatch+=ReadServer;
        Core.MessageProcessed+=Processed;
        Core.CharacterFilter.Death+=Died;
    }
    void Processed(object sender, MessageProcessedEventArgs args)
    {
        if(args.Message.Type!=0x12345678)return;
        var bytes=new byte[args.Size];
        System.Runtime.InteropServices.Marshal.Copy(new IntPtr(args.Data),bytes,0,bytes.Length);
        if(BitConverter.ToString(bytes)=="78-56-34-12-FE-ED")Host.Actions.AddChatText("processed buffer matches wire",3);
    }
    void Resized(object sender, RegionChange3DEventArgs args)
    {
        if(Host.Actions.Region3D==new System.Drawing.Rectangle(20,32,1100,640) && Host.Actions.RegionWindow.Width==1440)
            Host.Actions.AddChatText("resized viewport",3);
    }
    void Fellow(object sender, Decal.Adapter.Wrappers.ChangeFellowshipEventArgs args)
    {
        Host.Actions.AddChatText("fellow "+args.Type+" "+args.Id,3);
    }
    void ReadClient(object sender, NetworkMessageEventArgs args)
    {
        var msg=args.Message;
        if(msg.Type==0xf7b1 && msg.Value<int>("action")==166 && msg.RawData.Length==16)
            Host.Actions.AddChatText("panel "+msg.RawData[12]+" seq "+BitConverter.ToInt32(msg.RawData,4),3);
    }
    void ReadServer(object sender, NetworkMessageEventArgs args)
    {
        var msg=args.Message;
        if(msg.Type==0x12345678 && BitConverter.ToString(msg.RawData)=="78-56-34-12-FE-ED")
            Host.Actions.AddChatText("unknown raw extension",3);
        if(msg.Type==0xf745 && msg.Value<int>("object")==99)
        {
            var model=msg.Struct("model");
            var palette=model.Struct("palettes").Struct(0);
            if(BitConverter.ToString(palette.RawData)=="03-00-02-04" && model.Struct("textures").Struct(0).Value<int>("new")==5 &&
                model.Struct("models").Struct(0).Value<int>("model")==9)
                Host.Actions.AddChatText("create appearance and palette slice",3);
        }
        if(msg.Type!=0xf7b0)return;
        if(msg.Value<int>("event")==0x2c0)
        {
            var fellow=msg.Struct("fellow");
            if(fellow.Value<string>("name")=="Bob" && fellow.Value<int>("maxHealth")==100)
                Host.Actions.AddChatText("fellow health "+fellow.Value<int>("curHealth"),3);
        }
        if(msg.Value<int>("event")==0x13)
        {
            var vectors=msg.Struct("vectors");
            var options=msg.Struct("options");
            if(vectors.Value<int>("attributeFlags")==0x41 && vectors.Struct("strength").Value<int>("raised")==3 &&
                vectors.Struct("health").Value<int>("current")==100 && options.Value<int>("options")==unchecked((int)0x80010000) &&
                options.Value<int>("optionFlags")==unchecked((int)0x80000001) && options.Value<int>("unk20mask3")==0x33 &&
                options.Struct("tab1").Struct(0).Value<int>("spell")==700 && options.Struct("tab8").Count==0 &&
                options.Struct("shortcuts").Struct(0).Value<int>("target")==99 && options.Struct("fillcomps").Struct(0).Value<int>("count")==42)
                Host.Actions.AddChatText("login attributes vitals and options",3);
            var skill=vectors.Struct("skills").Struct(0).Struct("value");
            var properties=msg.Struct("properties");
            var quality=properties.Struct("dwords").Struct(0);
            if(quality.Value<int>("key")==19 && quality.Value<int>("value")==77 && quality.RawData.Length==8)
                Host.Actions.AddChatText("typed login qualities",3);
            if(properties.Value<int>("flags")==255 && properties.Struct("qwords").Struct(0).Value<long>("value")==-2 &&
                properties.Struct("booleans").Struct(0).Value<int>("value")==1 &&
                properties.Struct("doubles").Struct(0).Value<double>("value")==1.5 &&
                properties.Struct("strings").Struct(0).Value<string>("value")=="Hi" &&
                properties.Struct("resources").Struct(0).Value<int>("value")==0x06000002 &&
                properties.Struct("links").Struct(0).Value<int>("value")==99 &&
                properties.Struct("positions").Struct(0).Struct("value").Value<float>("x")==1)
                Host.Actions.AddChatText("all eight login quality tables",3);
            if((vectors.Value<int>("flags")&2)!=0 && skill.Value<int>("raised")==12 &&
                skill.Value<int>("xp")==12345 && skill.Value<int>("bonus")==5 && Host.Actions.ChatState)
                Host.Actions.AddChatText("skill and chat snapshot",3);
        }
        if(msg.Value<int>("event")==0xc9)
        {
            var item=Core.WorldFilter[msg.Value<int>("object")];
            if((msg.Value<int>("flags")&0x3080)==0x3080 && msg.Value<float>("protAcid")==6 &&
                item.Values((Decal.Adapter.Wrappers.DoubleValueKey)167772164,0)==8 &&
                msg.Struct("qwords").Struct(0).Value<long>("value")==-2L &&
                msg.Struct("resources").Struct(0).Value<int>("value")==100663552)
                Host.Actions.AddChatText("complete armor appraisal",3);
        }
    }
    void Died(object sender, Decal.Adapter.Wrappers.DeathEventArgs args)
    {
        if(args.Text=="Drudge")Host.Actions.AddChatText("character death",3);
    }
    void Click(int id)
    {
        if(id==hud && view.Visible)Host.Actions.AddChatText("toolbar click",3);
    }
    protected override void Shutdown()
    {
        Service.HudBarInstance.Clicked-=Click;
        RegionChange3D-=Resized;
        Core.CharacterFilter.ChangeFellowship-=Fellow;
        Core.EchoFilter.ClientDispatch-=ReadClient;
        Core.EchoFilter.ServerDispatch-=ReadServer;
        Core.MessageProcessed-=Processed;
        Core.CharacterFilter.Death-=Died;
        Service.HudBarInstance.RemoveHud(hud);
        view.Dispose();
    }
}

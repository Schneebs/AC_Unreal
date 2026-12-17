using System;
using Decal.Adapter;
using Decal.Adapter.Messages;
using Decal.Adapter.Wrappers;
using Decal.Interop.Filters;
using Decal.Interop.Inject;

// Built with the installed retail SDK. The application may select only one
// registered entry from this DLL at a time.
public class ServiceFixture : ServiceBase
{
    sealed class Reply : AdapterMessageResponseEventArgs
    {
        public Reply(bool success):base(success){}
    }
    void Mark(string text){Core.Actions.AddChatText(text,3);}
    public override string ReferenceName {get{return "Test.Service";}}
    protected override void Startup()
    {
        if(!CoreManager.ServiceRunning || ExtensionType!=DecalExtensionType.Service ||
           Core.Service<ServiceFixture>()!=this || Core.Service(ReferenceName)!=this)
            throw new Exception("Service not registered before Startup");
        DirectoryResolve+=delegate(object sender,DirectoryResolveEventArgs e){
            if(sender==this && e.Path==@"example\key")e.Result="resolved";
        };
        Mark((string)Core.Decal.GetObject(@"services\Test.Service\example\key"));
        if(Core.Decal.GetObject(@"services\Other.Service\example\key")!=null)
            throw new Exception("Foreign directory matched");
        Core.ServiceInitComplete+=delegate{Mark("service ready");};
        Core.FilterInitComplete+=delegate{Mark("filters ready");};
        Core.PluginInitComplete+=delegate{Mark("plugins ready");};
        Core.PluginTermComplete+=delegate{Mark("plugins stopped");};
        Core.FilterTermComplete+=delegate{Mark("filters stopped");};
        Core.ServiceTermComplete+=delegate{if(Core.Service(ReferenceName)==null)Mark("service stopped");};

        // The retail base request has an internal constructor.
        var request=(AdapterMessageEventArgs)Activator.CreateInstance(typeof(AdapterMessageEventArgs),true);
        var first=new object();
        var second=new object();
        AdapterMessage+=delegate(object sender,AdapterMessageEventArgs e){if(sender==Core)e.AddHandler(first);};
        AdapterMessage+=delegate{throw new Exception("Independent listener");};
        AdapterMessage+=delegate(object sender,AdapterMessageEventArgs e){e.AddHandler(second);};
        request.MessageComplete+=delegate(object sender,AdapterMessageResponseEventArgs e){
            if(sender==request)Mark("reply "+e.Succeeded+" "+e.Complete);
        };
        SendAdapterMessage(request);
        try{request.AddHandler(this);throw new Exception("Accepted a late handler");}
        catch(InvalidOperationException){}
        request.SetComplete(first,new Reply(false));
        request.SetComplete(second,new Reply(true));
    }
    protected override void OnBeforePlugins(){Mark("before plugins");}
    protected override void OnAfterPlugins(){Mark("after plugins");}
    protected override void Shutdown(){Mark("shutdown");}
}

public class DataFixture : PluginBase
{
    protected override void Startup()
    {
        var player=Core.CharacterFilter;
        player.Logoff+=delegate(object sender,LogoffEventArgs e){Core.Actions.AddChatText(e.Type+" "+player.Id,3);};
        player.LoginComplete+=delegate{
            var attributes=((ICharacterStats)player.Underlying).get_Attribute(eAttributeID.eAttrStrength);
            var actor=Core.WorldFilter[52];
            if(player.Characters.Count==2 && player.Characters[1].Index==1 && player.Characters[1].Id==44 &&
                player.Characters[1].Name=="Bob" && player.GetCharProperty(19)==77 &&
                attributes.Creation==100 && attributes.Base==200 && attributes.Buffed==220 &&
                actor.Offset().Y==8 && actor.Orientation().W==1 && Core.WorldFilter[51].Offset()==null)
                Core.Actions.AddChatText("login data",3);
        };
        protectedCheck();
    }
    void protectedCheck()
    {
        ServerDispatch+=delegate(object sender,NetworkMessageEventArgs e){
            if(e.Message.Type==0x2cd && Core.CharacterFilter.GetCharProperty(19)==88 &&
                Core.WorldFilter[52].Orientation().Z==1)Core.Actions.AddChatText("live data",3);
        };
    }
    protected override void Shutdown(){}
}

[View("Classic.xml")]
public class ClassicFixture : PluginBase
{
    [ControlReference("choice")] ChoiceWrapper choice=null;
    [ControlReferenceArray("left","right")] StaticWrapper[] labels=null;
    void Mark(string text){Host.Actions.AddChatText(text,3);}
    protected override void Startup()
    {
        if(choice==null || labels==null || labels.Length!=2 || labels[1].Id!=17)
            throw new Exception("Missing classic references");
        var controls=DefaultView.Controls;
        var layout=controls["layout"];
        var image=layout.ChildById(13);
        var input=layout.ChildByIndex(2);
        if(image==null || input==null || image!=DefaultView["image"] || input!=controls["input"].Underlying ||
           layout.ChildById(17)!=labels[1].Underlying || layout.ChildCount!=7)
            throw new Exception("Named and child lookups did not share control instances");
        DefaultView["layout"].DestroyChild(18,ePositionType.ePositionByID);
        if(layout.ChildCount!=6 || layout.ChildById(18)!=null || controls["temporary"]!=null)
            throw new Exception("Destroyed control is still registered");
        var button=(ButtonWrapper)controls["image"];
        button.Hit+=delegate{Mark("image hit");};
        button.Unhit+=delegate{Mark("image unhit");};
        button.Canceled+=delegate{Mark("image canceled");};
        button.Click+=delegate{Mark("image clicked");};
        var edit=(TextBoxWrapper)controls["input"];
        edit.Begin+=delegate{Mark("begin");};
        edit.Change+=delegate(object sender,TextBoxChangeEventArgs e){Mark("text "+e.Text);};
        edit.End+=delegate(object sender,TextBoxEndEventArgs e){Mark("end "+e.Success);};
        choice.DropDown+=delegate{Mark("opening");choice.Add("new item",123);};
        choice.Change+=delegate{Mark("picked "+choice.Data[choice.Selected]);};
        DefaultView.Activated=true;
    }
    [ControlEvent("push","Hit")]
    void Hit(object sender,ControlEventArgs e){Mark("hit "+e.Id);}
    [ControlEvent("push","Unhit")]
    void Unhit(object sender,ControlEventArgs e){Mark("unhit "+e.Id);}
    [ControlEvent("push","Click")]
    void Click(object sender,ControlEventArgs e){Mark("clicked "+e.Id);}
    [ControlEvent("push","Canceled")]
    void Cancel(object sender,ControlEventArgs e){Mark("canceled "+e.Id);}
    [ControlEvent("push","Destroy")]
    void Destroy(object sender,ControlEventArgs e){Mark("destroy "+e.Id);}
    protected override void Shutdown(){Mark("shutdown");}
}

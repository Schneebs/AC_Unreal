using System;
using Decal.Adapter;
using Decal.Adapter.Wrappers;

// Compile against the installed retail SDK and run through the normal host.
[WireUpBaseEvents]
public class RetailHookFixture : PluginBase
{
    void Mark(string text) { Host.Actions.AddChatText(text,3); }
    EventHandler probe;
    public event EventHandler BindingProbe
    {
        add { probe+=value; }
        remove { probe-=value; Mark("binding removed"); }
    }
    [BaseEvent("BindingProbe")]
    void Bound(object sender,EventArgs args) { Mark("binding active"); }

    protected override void Startup()
    {
        if(probe!=null)probe(this,EventArgs.Empty);
        var inventory=Core.WorldFilter.GetInventory();
        inventory.Disposing+=delegate(object sender,EventArgs args){Mark("disposed inventory "+(sender==inventory));};
        inventory.Dispose();
        Core.StatusBoxMessage+=delegate(object sender,StatusTextInterceptEventArgs args){args.Eat=true;};
        Core.StatusBoxMessage+=delegate{throw new InvalidOperationException("test status listener");};
        Core.StatusBoxMessage+=delegate(object sender,StatusTextInterceptEventArgs args){Mark("status "+args.Text+" "+args.Eat);args.Eat=false;};
        ChatBoxMessage+=delegate(object sender,ChatTextInterceptEventArgs args){args.Eat=true;};
        ChatBoxMessage+=delegate(object sender,ChatTextInterceptEventArgs args){args.Eat=false;};
        ItemSelected+=delegate(object sender,ItemSelectedEventArgs args){Mark("selection "+(sender==Core)+" "+args.ItemGuid);};
        var character=Core.CharacterFilter;
        character.StatusMessage+=delegate(object sender,StatusMessageEventArgs args){Mark("server status "+args.Type+" ["+args.Text+"]");};
        var world=Core.WorldFilter;
        world.FailToAddTradeItem+=delegate{Mark("trade item failed");};
        world.FailToCompleteTrade+=delegate{Mark("trade failed");};
        world.ReleaseObject+=delegate(object sender,ReleaseObjectEventArgs args){
            Mark("releasing "+args.Released.Id+" "+(world[91]==args.Released));
            args.Released.Disposing+=delegate{Mark("released wrapper disposed");};
        };
        world.ReleaseDone+=delegate{Mark("release done "+(world[91]==null));};
        GraphicsReset+=delegate(object sender,EventArgs args){Mark("graphics reset "+(sender==Host.Render));};
        Core.IDQueue.UserIDRequestProcessed+=delegate(object sender,Decal.Adapter.IDQueue.UserIDRequestProcessedEventArgs args){Mark("user ID "+args.ObjectId);};
        character.LoginComplete+=delegate{Core.IDQueue.ShortcircuitID(7);};
        character.LoginComplete+=delegate{Mark(String.Format("login {0:X8} {1:X8} {2}",character.CharacterOptions,character.CharacterOptionFlags,character.SpellBar(0)[0]));};
        character.ChangeSettings+=delegate(object sender,SettingsEventArgs args){Mark("options "+args.Setting);};
        character.ChangeSettingsFlags+=delegate(object sender,ChangeSettingsFlagsEventArgs args){Mark("flags "+args.Settings);};
        character.ChangeVital+=delegate(object sender,ChangeVitalEventArgs args){Mark("vital "+args.Type+" "+args.Amount);};
        character.ChangeOption+=delegate(object sender,ChangeOptionEventArgs args){Mark("option "+args.Option+" "+args.Value);};
        character.SpellCast+=delegate(object sender,SpellCastEventArgs args){Mark("cast "+args.EventType+" "+args.TargetId);};
        character.SpellbookChange+=delegate(object sender,SpellbookEventArgs args){Mark("book "+args.Type+" "+args.Spell+" "+character.SpellBook.Contains(args.Spell));};
        character.ChangeSpellbar+=delegate(object sender,ChangeSpellbarEventArgs args){Mark("bar "+args.Type+" "+args.Tab+" "+args.Slot+" "+args.SpellId+" "+character.SpellBar(args.Tab).Count);};
    }
    protected override void Shutdown() { Mark("shutdown"); }
}

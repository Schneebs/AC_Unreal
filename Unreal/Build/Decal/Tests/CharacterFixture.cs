using System;
using Decal.Adapter;

// This plugin reads character data without requesting VVS or game actions.
[WireUpBaseEvents]
public class CharacterFixture : PluginBase
{
    protected override void Startup() {}
    protected override void Shutdown() {}

    [BaseEvent("LoginComplete", "CharacterFilter")]
    void Entered(object sender, EventArgs args)
    {
        var character=Core.CharacterFilter;
        Host.Actions.AddChatText(String.Format("rank={0} flags={1:X8} spells={2} population={3}",
            character.Rank,character.CharacterOptionFlags,character.SpellBook.Count,character.ServerPopulation),3);
    }
}

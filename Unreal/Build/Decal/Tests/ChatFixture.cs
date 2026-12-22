// Deliberately compiled against the installed SDK, never against the shim.
using System;
using Decal.Adapter;
using Decal.Adapter.Wrappers;

[FriendlyName("Bridge test")]
[WireUpBaseEvents]
public class ChatFixture : PluginBase
{
    protected override void Startup()
    {
        Core.CharacterFilter.Logoff += Left;
        ChatBoxMessage += ReadChat;
        Host.Actions.AddChatText("startup", 3);
        for(int target=1;target<=5;target++)Host.Actions.AddChatText("broadcast", 6, target);
        for(int target=1;target<=5;target++)Host.Actions.AddChatTextRaw("broadcast", 6, target);
        Host.Actions.AddChatText("repeat", 3, 1);
        Host.Actions.AddChatText("repeat", 3, 1);
        Host.Actions.AddChatText("color", 3, 1);
        Host.Actions.AddChatText("color", 4, 2);
    }

    [BaseEvent("PluginInitComplete")]
    void Initialized(object sender, EventArgs args) { Host.Actions.AddChatText("init", 3); }

    [BaseEvent("LoginComplete", "CharacterFilter")]
    void Entered(object sender, EventArgs args)
    {
        var self = CoreManager.Current.CharacterFilter;
        Core.Actions.AddChatText(self.Id + ":" + self.Name + "@" + self.Server, 3, 1);
    }

    void Left(object sender, LogoffEventArgs args) { Host.Actions.AddChatText("logoff", 3); }

    void ReadChat(object sender, ChatTextInterceptEventArgs args)
    {
        Core.Actions.AddChatTextRaw(args.Color + ":" + args.Text, 3);
    }

    protected override void Shutdown()
    {
        ChatBoxMessage -= ReadChat;
        Core.CharacterFilter.Logoff -= Left;
        Host.Actions.AddChatText("shutdown", 3);
    }
}

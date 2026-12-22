using System;
using Decal.Adapter;
using Decal.Interop.Filters;
using Decal.Interop.Net;
using Decal.Interop.SpellFilter;

// Compile against the retail PIAs. Subscribe only through ComFilter so the
// test cannot accidentally request network delivery via the managed hook.
public class NetInteropFixture : PluginBase
{
    EchoFilter2 echo;
    void Mark(string text){Host.Actions.AddChatText(text,3);}

    protected override void Startup()
    {
        echo=(EchoFilter2)Host.ComFilter("DecalFilters.EchoFilter2");
        echo.EchoServer+=Server;
        echo.EchoClient+=Client;
    }

    void Server(IMessage2 message)
    {
        if(message.Type!=0xf745)return;
        var id=(int)message.get_Value("object");
        var model=message.get_Struct("model");
        var colors=model.get_Struct("palettes");
        var rows=(IMessageIterator)colors;
        int first=rows.NextObjectIndex.get_NextInt("palette");
        var other=(IMessageIterator)message.get_Struct(1).get_Struct("palettes");
        var second=rows.NextObjectIndex;
        int last=second.get_NextInt("palette");
        if((byte)model.get_Value("paletteCount")!=2 || colors.Count!=2 ||
            other.NextObjectIndex.get_NextInt("palette")!=first ||
            second.get_NextInt("offset")!=8 || second.get_NextInt("length")!=8 ||
            colors.get_RawValue(0).Length!=4 || rows.NextObjectIndex!=null ||
            message.Begin.get_NextInt("object")!=id || message.RawData[0]!=0x45)return;
        rows.Reset();
        if(rows.NextObjectIndex.get_NextInt("palette")!=first)return;
        Mark("item "+id+" "+first+" "+last);
        if(id==52)echo.EchoServer-=Server;
    }

    void Client(IMessage2 message)
    {
        if(message.Type!=0xf7b1)return;
        ISpells spells=new SpellsClass();
        var spell=spells.get_SpellByID(42);
        if(spell==null || spells.get_SpellByName(spell.Name).SpellID!=42 ||
            spells.get_SpellByID(999)!=null || !spells.get_SpellKnown(42))return;
        Mark("client "+message.get_Value("sequence")+" "+spell.Name+" "+spells.Server);
        echo.EchoClient-=Client;
    }

    protected override void Shutdown()
    {
        echo.EchoServer-=Server;
        echo.EchoClient-=Client;
        Mark("detached");
    }
}

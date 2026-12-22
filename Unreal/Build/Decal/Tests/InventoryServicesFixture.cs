using System;
using System.Drawing;
using System.Reflection;
using Decal.Adapter;
using Decal.Adapter.IDQueue;
using Decal.Adapter.Wrappers;

// Compile against the retail SDK, then execute unchanged in the compatibility host.
[WireUpBaseEvents]
public class InventoryServicesFixture : PluginBase
{
    class Queue : FairRoundRobinScheduleQueue<string,int>
    {
        public Queue():base(1,-1) {}
        protected override bool IsActionValidNow(int action){return action!=7;}
        protected override bool IsActionPermanentlyInvalid(int action){return action==8;}
    }
    Hud hud;
    int pointers;
    int checkedQualities;
    static void Require(bool ok,string message){if(!ok)throw new Exception(message);}
    protected override void Startup()
    {
        var queue=new Queue();
        int removed=0;
        queue.OnActionRemoved+=delegate(object sender,Queue.ActionRemovedEventArgs e){removed++;};
        queue.Enqueue("A",1,DateTime.MaxValue);
        queue.Enqueue("A",2,DateTime.MaxValue);
        queue.Enqueue("B",1,DateTime.MaxValue);
        Require(queue.ActionCount==2 && queue.CallerCount==2,"shared ID was duplicated");
        string caller=null;
        Require(queue.GetNextAction(ref caller)==1 && caller=="B","new caller priority");
        Require(queue.GetNextAction(ref caller)==1 && caller=="A","round robin caller order");
        Require(queue.ActionCount==1 && removed==1,"shared retry limit/removal");
        queue.Enqueue("B",2,DateTime.MaxValue);
        queue.GetNextAction(ref caller);
        Require(queue.GetCallersForAction(2)[0]=="A","caller listing changed with scheduler turns");
        queue.DeleteCaller("B");
        Require(queue.ActionCount==1,"deleting one caller discarded a shared request");
        queue.DeleteCaller("A");
        Require(queue.ActionCount==0 && removed==2,"last caller did not remove request");
        queue.Enqueue("A",7,DateTime.MaxValue);
        queue.Enqueue("A",8,DateTime.MaxValue);
        queue.Enqueue("B",9,DateTime.Now.AddSeconds(-10));
        Require(queue.GetNextAction(ref caller)==-1 && queue.ActionCount==1 && removed==4,"expiry or invalid-object handling");
        queue.ClearAll();
        Require(queue.CallerCount==0 && queue.ActionCount==0,"queue clear");
        Host.Actions.AddChatText("fair ID scheduling verified",3);
        ServerDispatch+=CheckQuality;
    }
    void CheckQuality(object sender,NetworkMessageEventArgs e)
    {
        var msg=e.Message;
        var item=Core.WorldFilter[51];
        switch(msg.Type)
        {
            case 0x2d6:
                Require(msg.Value<int>("object")==51 && msg.Value<int>("key")==7,"string owner and key");
                Require(BitConverter.ToInt32(msg.RawValue("object"),0)==51 && BitConverter.ToInt32(msg.RawValue("key"),0)==7,"string raw field offsets");
                Require(item.Values((StringValueKey)7)==msg.Value<string>("value"),"string state before dispatch");
                break;
            case 0x1d8:Require(!item.Exists((StringValueKey)7),"stale inscription");break;
            case 0x2ce:Require(item.Values((LongValueKey)107)==25,"current mana");break;
            case 0x1d2:Require(!item.Exists((LongValueKey)107) && item.Values((LongValueKey)108)==100,"mana removal");break;
            case 0x2cd:Require(Core.CharacterFilter.GetCharProperty(25)==50,"character level");break;
            case 0x1d1:Require(Core.CharacterFilter.GetCharProperty(25)==0,"removed character property");break;
            case 0x2e8:Require(msg.Value<int>("object")==43 && msg.Struct("value").Value<int>("current")==79,"public vital");break;
            case 0x2d4:Require(item.Values((DoubleValueKey)167)==1.5,"floating quality");break;
            case 0x1d6:Require(!item.Exists((DoubleValueKey)167),"removed float");break;
            default:return;
        }
        ++checkedQualities;
    }
    protected override void Shutdown(){if(hud!=null)hud.Dispose();}
    [BaseEvent("LoginComplete","CharacterFilter")]
    void Entered(object sender,EventArgs e)
    {
        if(Core.CharacterFilter.Id==44)
        {
            Require(Core.IDQueue.ActionCount==0,"ID queue survived character switch");
            Require(Core.CharacterFilter.Attributes[CharFilterAttributeType.Strength].Buffed==0,"attributes survived character switch");
            Require(Core.CharacterFilter.UnassignedXP==0,"XP survived character switch");
            Host.Actions.AddChatText("inventory services reset verified",3);
            return;
        }
        hud=Host.Render.CreateHud(new Rectangle(100,200,200,100));
        hud.Enabled=true;
        Core.IDQueue.AddToQueue(51);
        Core.IDQueue.AddToQueue(51);
        Core.IDQueue.AddToQueue(52,DateTime.MaxValue);
        Require(Core.IDQueue.ActionCount==2,"ID requests not coalesced");
        Require(Core.IDQueue.GetCallersForAction(51)[0]==Assembly.GetExecutingAssembly(),"ID request lost original plugin identity");
    }
    [BaseEvent("WindowMessage")]
    void Pointer(object sender,WindowMessageEventArgs e)
    {
        int x=(short)(e.LParam&65535),y=(short)(e.LParam>>16);
        int[,] expected={{120,220},{140,240},{160,260},{160,260}};
        Require(pointers<4 && x==expected[pointers,0] && y==expected[pointers,1],"HUD coordinates jumped after moving its region");
        hud.Region=new Rectangle(900-pointers*100,800,200,100);
        if(++pointers==4)Host.Actions.AddChatText("absolute HUD drag verified",3);
    }
    [BaseEvent("ChatBoxMessage")]
    void Chat(object sender,ChatTextInterceptEventArgs e)
    {
        if(e.Text!="verify ID")return;
        Require(checkedQualities==10,"missing quality callbacks");
        Require(Host.Underlying.Hooks.ObjectHeight(53)==2.25f && Core.Actions.Underlying.ObjectHeight(53)==2.25f &&
            Core.Actions.Underlying.ObjectHeight(54)==0f,"physical height hooks");
        Require(!Core.WorldFilter[52].Exists((LongValueKey)107) && Core.WorldFilter[52].Values((LongValueKey)108)==100,"header-only mana removal");
        Require(Core.WorldFilter[52].Values((StringValueKey)7)=="Live","header-only string delta");
        Host.Actions.AddChatText("live quality and height hooks verified",3);
        Require(Core.IDQueue.ActionCount==1 && Core.IDQueue.GetCallersForAction(51).Count==0,"identify response did not complete queued ID");
        Core.IDQueue.DeleteCaller(Assembly.GetExecutingAssembly());
        Require(Core.IDQueue.ActionCount==0,"plugin cancellation left requests behind");
        Core.IDQueue.AddToQueue(52);
        Host.Actions.AddChatText("ID completion and cancellation verified",3);
    }
}

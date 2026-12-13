using System;
using Decal.Adapter;
using Decal.Adapter.Wrappers;

// Built against the retail SDK: checks the events used by MagTools' vendor,
// inventory and trade helpers, including retained object references.
[WireUpBaseEvents]
public class MagServicesFixture : PluginBase
{
    int moves,vendors,trades,logins;
    WorldObject retained;
    static void Require(bool ok,string why){if(!ok)throw new Exception(why);}
    protected override void Startup()
    {
        Core.WorldFilter.MoveObject+=(s,e)=>{
            Require(e.Moved.Id==51&&e.Moved.RawCoordinates().X==12,"wrong moved object");
            Require(object.ReferenceEquals(retained,e.Moved),"movement replaced inventory identity");moves++;
        };
        Core.WorldFilter.ApproachVendor+=(s,e)=>{
            var v=e.Vendor;
            Require(e.MerchantId==55&&object.ReferenceEquals(v,Core.WorldFilter.OpenVendor),"wrong vendor");
            Require(v.Count==1&&v.First==v[200]&&v[200].Name=="Lead Scarab","missing vendor inventory");
            Require(Host.Actions.OpenedContainer==55&&Core.WorldFilter.GetByContainer(55).Count==1,"vendor stock missing from opened container");
            Require(v.MaxValue==100000&&v.SellRate==1&&v.BuyRate==0.5f&&v.Categories==-1,"wrong vendor rates");vendors++;
        };
        Core.WorldFilter.EnterTrade+=(s,e)=>{Require(e.TraderId==43&&e.TradeeId==44,"wrong trade peers");trades++;};
        Core.WorldFilter.AcceptTrade+=(s,e)=>{Require(e.TargetId==44,"wrong trade acceptance");trades++;};
        Core.WorldFilter.EndTrade+=(s,e)=>{Require(e.ReasonId==1,"wrong trade close");trades++;};
        Core.WorldFilter.AddTradeItem+=(s,e)=>{Require(e.ItemId==51&&e.SideId==2,"wrong trade item or side");trades++;};
        Core.WorldFilter.DeclineTrade+=(s,e)=>{Require(e.TraderId==44,"wrong trade decline");trades++;};
        Core.WorldFilter.ResetTrade+=(s,e)=>{Require(e.TraderId==43,"wrong trade reset");trades++;};
        Core.WorldFilter.FailToAddTradeItem+=(s,e)=>{Require(e.ItemId==52&&e.ReasonId==17,"wrong trade failure");trades++;};
    }
    [BaseEvent("LoginComplete","CharacterFilter")]
    void Login(object sender,EventArgs e)
    {
        if(++logins==1)
        {
            retained=Core.WorldFilter[51];
            Host.Actions.TradeAdd(51);Host.Actions.TradeAccept();Host.Actions.TradeDecline();
            Host.Actions.TradeReset();Host.Actions.TradeEnd();
            Host.Actions.FellowshipSetOpen(true);Host.Actions.FellowshipRecruit(44);
        }
        else Require(Core.WorldFilter.OpenVendor==null&&Host.Actions.OpenedContainer==0&&Core.WorldFilter.GetByContainer(55).Count==0,"vendor leaked across login");
    }
    protected override void Shutdown()
    {
        Require(moves==1&&vendors==1&&trades==7&&logins==2,"missing or duplicate MagTools SDK events");
        Host.Actions.AddChatText("MagTools SDK events and actions verified",3);
    }
}

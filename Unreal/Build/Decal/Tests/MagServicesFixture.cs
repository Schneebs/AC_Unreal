using System;
using Decal.Adapter;
using Decal.Adapter.Wrappers;

// Built against the retail SDK: checks the events used by MagTools' vendor,
// inventory and trade helpers, including retained object references.
[WireUpBaseEvents]
public class MagServicesFixture : PluginBase
{
    int moves,vendors,trades,logins,inventoryChecks,vendorIds,manaChanges;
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
            v.SetFilter(new ByNameFilter("unlisted"));
            Require(v.Count==0 && v[200]!=null && Core.WorldFilter.GetByContainer(55).Count==1,"vendor display filter hid stock from ID or container lookup");
            v.SetFilter(new ByAllFilter());
            Require(v.MaxValue==100000&&v.SellRate==1&&v.BuyRate==0.5f&&v.Categories==-1,"wrong vendor rates");vendors++;
        };
        Core.WorldFilter.ChangeObject+=(s,e)=>{
            if(e.Change==WorldChangeType.ManaChange)
            {
                Require(object.ReferenceEquals(retained,e.Changed)&&retained.Exists(LongValueKey.CurrentMana)&&retained.Values(LongValueKey.CurrentMana)==0,"wrong item or amount on depletion");
                manaChanges++;
            }
            if(e.Change==WorldChangeType.VendorIdentReceived)
            {
                Require(object.ReferenceEquals(e.Changed,Core.WorldFilter.OpenVendor[200]),"vendor appraisal used a different item");
                Require(e.Changed.Values(LongValueKey.Value)==42,"vendor appraisal did not update its item");vendorIds++;
            }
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
            Require(retained.Values(LongValueKey.UsageMask)==16&&retained.Values(LongValueKey.Unknown10)==655368,"target mask and activation flags mixed");
            Require(retained.Values(LongValueKey.UsesRemaining)==3&&retained.Values(LongValueKey.UsesTotal)==10,"missing uses at login");
            Require(retained.Values(LongValueKey.MissileType)==4&&retained.Values(LongValueKey.Coverage)==512,"missing ammunition or coverage");
            Require(retained.Values(StringValueKey.SecondaryName)=="Swords"&&retained.Values(DoubleValueKey.ApproachDistance)==2.5,"missing public name or range");
            Require(retained.Values(LongValueKey.Slot)==-1&&Core.WorldFilter.GetByContainer(43).Quantity==4,"wrong slot default or stack quantity");
            Host.Actions.TradeAdd(51);Host.Actions.TradeAccept();Host.Actions.TradeDecline();
            Host.Actions.TradeReset();Host.Actions.TradeEnd();
            Host.Actions.FellowshipSetOpen(true);Host.Actions.FellowshipRecruit(44);
        }
        else Require(Core.WorldFilter.OpenVendor==null&&Host.Actions.OpenedContainer==0&&Core.WorldFilter.GetByContainer(55).Count==0,"vendor leaked across login");
    }
    [BaseEvent("ChatBoxMessage")]
    void CheckInventory(object sender,ChatTextInterceptEventArgs e)
    {
        if(e.Text=="first appraisal")
        {
            Require(Math.Abs((new DateTime(1970,1,1).AddSeconds(retained.LastIdTime)-DateTime.UtcNow).TotalSeconds)<10,"wrong appraisal clock");
            Require(retained.SpellCount==1&&retained.Values(LongValueKey.SpellCount)==1&&retained.Values(LongValueKey.ActiveSpellCount)==1,"inconsistent spell counts");
            string name;double distance;bool flag;
            Require(retained.Exists(StringValueKey.SecondaryName,out name)&&name=="Swords"&&
                retained.Exists(DoubleValueKey.ApproachDistance,out distance)&&distance==2.5&&
                retained.Exists((BoolValueKey)3,out flag)&&!flag,"present false or header values lost on appraisal");
            inventoryChecks++;
        }
        if(e.Text=="second appraisal")
        {
            Require(retained.LastIdTime==1700000000,"replaying a cached appraisal changed its timestamp");
            Require(!retained.Exists(LongValueKey.WieldReqValue)&&!retained.LongKeys.Contains((int)LongValueKey.WieldReqValue),"obsolete wield requirement retained");
            Require(retained.Values(LongValueKey.Value)==25&&retained.Values(LongValueKey.UsesRemaining)==0,"lost header fallback or depleted count");
            Require(!retained.Exists((BoolValueKey)3)&&retained.SpellCount==0&&retained.ActiveSpellCount==0,"obsolete flags or spells retained");
            inventoryChecks++;
        }
        if(e.Text=="mana cleared")
        {
            Require(!retained.Exists(LongValueKey.CurrentMana),"full appraisal retained a stale mana reading");
            inventoryChecks++;
        }
    }
    protected override void Shutdown()
    {
        Require(moves==1&&vendors==1&&trades==7&&logins==2&&inventoryChecks==3&&vendorIds==1&&manaChanges==1,"missing or duplicate MagTools SDK events");
        Host.Actions.AddChatText("MagTools SDK events and actions verified",3);
    }
}

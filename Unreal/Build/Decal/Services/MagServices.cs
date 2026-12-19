using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using Decal.Adapter;

namespace Decal.Adapter.Wrappers
{
    public class MoveObjectEventArgs : EventArgs {public WorldObject Moved {get;internal set;}}
    public class ApproachVendorEventArgs : EventArgs {public int MerchantId {get;internal set;} public Vendor Vendor {get;internal set;}}
    public class AcceptTradeEventArgs : EventArgs {public int TargetId {get;internal set;}}
    public class EnterTradeEventArgs : EventArgs {public int TraderId {get;internal set;} public int TradeeId {get;internal set;}}
    public class EndTradeEventArgs : EventArgs {public int ReasonId {get;internal set;}}
    public class AddTradeItemEventArgs : EventArgs {public int ItemId {get;internal set;} public int SideId {get;internal set;}}
    public class DeclineTradeEventArgs : EventArgs {public int TraderId {get;internal set;}}
    public class ResetTradeEventArgs : EventArgs {public int TraderId {get;internal set;}}
    public class FailToAddTradeItemEventArgs : EventArgs {public int ItemId {get;internal set;} public int ReasonId {get;internal set;}}
    public class Vendor : WorldObjectCollection
    {
        public int MerchantId {get;internal set;}
        public int MaxValue {get;internal set;}
        public float SellRate {get;internal set;}
        public float BuyRate {get;internal set;}
        public int Categories {get;internal set;}
        public WorldObject this[int id]=>Unfiltered.FirstOrDefault(o=>o.Id==id);
        internal Vendor(IEnumerable<WorldObject> items):base(items){}
    }
    public partial class WorldFilter
    {
        public event EventHandler<MoveObjectEventArgs> MoveObject;
        public event EventHandler<ApproachVendorEventArgs> ApproachVendor;
        public event EventHandler<AcceptTradeEventArgs> AcceptTrade;
        public event EventHandler<EnterTradeEventArgs> EnterTrade;
        public event EventHandler<EndTradeEventArgs> EndTrade;
        public event EventHandler<AddTradeItemEventArgs> AddTradeItem;
        public event EventHandler<DeclineTradeEventArgs> DeclineTrade;
        public event EventHandler<ResetTradeEventArgs> ResetTrade;
        public event EventHandler<FailToAddTradeItemEventArgs> FailToAddTradeItem;
        public event EventHandler FailToCompleteTrade;
        public Vendor OpenVendor {get;internal set;}
        internal void Moved(WorldObject item){MoveObject?.Fire(this,new MoveObjectEventArgs {Moved=item});}
        internal void VendorReady(){if(OpenVendor!=null)ApproachVendor?.Fire(this,new ApproachVendorEventArgs {MerchantId=OpenVendor.MerchantId,Vendor=OpenVendor});}
        internal void Trade(Message m)
        {
            if(m.Type!=0xf7b0)return;
            switch(m.Value<int>("event"))
            {
                case 0x1fd:EnterTrade?.Fire(this,new EnterTradeEventArgs {TraderId=m.Value<int>("trader"),TradeeId=m.Value<int>("tradee")});break;
                case 0x1ff:EndTrade?.Fire(this,new EndTradeEventArgs {ReasonId=m.Value<int>("reason")});break;
                case 0x200:AddTradeItem?.Fire(this,new AddTradeItemEventArgs {ItemId=m.Value<int>("item"),SideId=m.Value<int>("side")});break;
                case 0x202:AcceptTrade?.Fire(this,new AcceptTradeEventArgs {TargetId=m.Value<int>("trader")});break;
                case 0x203:DeclineTrade?.Fire(this,new DeclineTradeEventArgs {TraderId=m.Value<int>("trader")});break;
                case 0x205:ResetTrade?.Fire(this,new ResetTradeEventArgs {TraderId=m.Value<int>("trader")});break;
                case 0x207:FailToAddTradeItem?.Fire(this,new FailToAddTradeItemEventArgs {ItemId=m.Value<int>("item"),ReasonId=m.Value<int>("reason")});break;
                case 0x208:FailToCompleteTrade?.Fire(this,EventArgs.Empty);break;
            }
        }
    }
    public enum UIElementType {Smartbox=268436634,Chat=268436993,FloatChat1=268436741,FloatChat2=268436750,FloatChat3=268436751,FloatChat4=268436752,Examination=268436983,Vitals=268436986,EnvPack=268436989,Panels=268436991,TBar=268436995,Indicators=268437009,ProgressBar=268437011,Combat=268437173,Radar=268437202}
    public partial class HooksWrapper
    {
        // UIElementLookup is a raw retail UI pointer. Unreal's panels live in
        // another process, so use the SDK's "not found" result for pointer users.
        public IntPtr UIElementLookup(UIElementType type)=>IntPtr.Zero;
        public Rectangle UIElementRegion(UIElementType type)=>type==UIElementType.Smartbox?Region3D:DesktopContext.Region((int)type);
        public void UIElementMove(UIElementType type,int x,int y)=>DesktopContext.SetBounds((int)type,false,x,y);
        public void UIElementResize(UIElementType type,int width,int height)=>DesktopContext.SetBounds((int)type,true,width,height);
        public void Logout(){Companion.Request("LOGOUT",0);}
        public void DropItem(int id){Companion.Request("DROP",id);}
        public void FellowshipSetOpen(bool open){Companion.Request("FELLOWOPEN",open?1:0);}
        public void FellowshipQuit(){Companion.Request("FELLOWQUIT",0);}
        public void FellowshipDisband(){Companion.Request("FELLOWQUIT",1);}
        public void FellowshipRecruit(int id){Companion.Request("FELLOWRECRUIT",id);}
        public void TradeAdd(int id){Companion.Request("TRADEADD",id);}
        public void TradeAccept(){Companion.Request("TRADEACCEPT",0);}
        public void TradeDecline(){Companion.Request("TRADEDECLINE",0);}
        public void TradeReset(){Companion.Request("TRADERESET",0);}
        public void TradeEnd(){Companion.Request("TRADEEND",0);}
    }
    public partial class CharacterFilter {public int ServerPopulation {get;internal set;}}
}
namespace Decal.Adapter
{
    public partial class CoreManager
    {
        public Wrappers.DecalWrapper Decal {get;}=new Wrappers.DecalWrapper();
        public event EventHandler<EventArgs> RenderFrame;
        internal void Render(){RenderFrame?.Fire(this,EventArgs.Empty);}
    }
}

extern alias Retail;
using System;
using System.Windows.Forms;
using Decal.Adapter;
using Decal.Adapter.Wrappers;
using VirindiHotkeySystem;
using RetailKey = Retail::Decal.Adapter.Wrappers.HotkeyWrapper;

class LocalHotkeyChecks
{
    static void Require(bool matched,string message)
    {
        if(!matched)throw new Exception(message);
    }

    [STAThread]
    static int Main()
    {
        var system=CoreManager.Current.HotkeySystem;
        using(var retail=new RetailKey("Recall","Recall home",82,true,false,true))
        using(var local=new HotkeyWrapper("Recall","Recall home",82,true,false,true))
        {
            Require(retail.Title==local.Title && retail.Description==local.Description &&
                retail.VirtualKey==local.VirtualKey && retail.ControlState==local.ControlState &&
                retail.AltState==local.AltState && retail.ShiftState==local.ShiftState,"Retail key properties differ");
            system.AddHotkey("Navigation",local);
        }
        system.AddHotkey("Test","Recall","Second registration",65,false,false,false);
        var input=VHotkeySystem.Instance;
        var first=input.Registered[0];
        int hits=0;
        system.Hotkey+=(sender,args)=>{Require(args.Title=="Recall","Wrong key title");hits++;args.Eat=true;};
        first.SetShortcut(Keys.Control|Keys.B);
        using(var remapped=system.GetHotkey("Navigation","Recall"))
            Require(remapped.VirtualKey==66 && remapped.ControlState && !remapped.AltState && !remapped.ShiftState,
                "The key editor's changes were not visible to the SDK");
        Require(input.Invoke(first) && hits==1,"Registered callback did not consume the input");
        system.DeleteHotkey("Navigation","Recall");
        Require(!input.Invoke(first) && hits==1 && system.Exists("Recall") &&
            system.GetHotkey("Navigation","Recall")==null,"Deleting a key changed another group");
        system.Dispose();
        Require(!system.Exists("Recall") && input.Registered.Length==0,"Bindings survived disposal");
        Console.WriteLine("Original DHS key properties match. SDK binding, remap, consumption and group lifetime passed.");
        return 0;
    }
}

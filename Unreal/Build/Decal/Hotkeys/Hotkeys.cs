using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows.Forms;

namespace VirindiHotkeySystem
{
    public sealed class VHotkeyInfo
    {
        public sealed class cEatableFiredEventArgs : EventArgs { public bool Eat; }
        public event EventHandler<cEatableFiredEventArgs> Fired2;
        public string AssemblyName {get;}
        public string HotkeyName {get;}
        public string Description {get;}
        public Keys Shortcut {get;private set;}
        public bool AltState=>(Shortcut&Keys.Alt)!=0;
        public bool ControlState=>(Shortcut&Keys.Control)!=0;
        public Keys DefaultShortcut {get;}
        public void SetShortcut(Keys value){Shortcut=value;}
        public bool Enabled {get;}
        [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
        public VHotkeyInfo(string name,string description,int key,bool alt,bool control,bool shift)
            :this(System.Reflection.Assembly.GetCallingAssembly().GetName().Name,true,name,description,key,alt,control,shift){}
        public VHotkeyInfo(string assembly,bool enabled,string name,string description,int key,bool alt,bool control,bool shift)
        {
            AssemblyName=assembly;
            HotkeyName=name;
            Description=description;
            Enabled=enabled;
            Shortcut=(Keys)key|(alt?Keys.Alt:0)|(control?Keys.Control:0)|(shift?Keys.Shift:0);
            DefaultShortcut=Shortcut;
        }
        internal bool Fire()
        {
            var args=new cEatableFiredEventArgs();
            Fired2?.Invoke(this,args);
            return args.Eat;
        }
    }

    // Keys are scoped to a focused plugin view. The game forwards its view input over the host pipe.
    public sealed class VHotkeySystem : IMessageFilter
    {
        public delegate void delHotkeyHit(VHotkeyInfo key,ref bool eat);
        public event delHotkeyHit HotkeyHit;
        public static readonly VHotkeySystem Instance=new VHotkeySystem();
        public static VHotkeySystem InstanceReal {get{return Instance;}}
        public static bool Running {get{return true;}}
        private readonly List<VHotkeyInfo> registered=new List<VHotkeyInfo>();
        public VHotkeyInfo[] Registered {get{return registered.ToArray();}}
        public event Action<VHotkeyInfo,bool> RegistrationChanged;
        public void AddHotkey(VHotkeyInfo key)
        {
            if(registered.Contains(key))return;
            registered.Add(key);
            RegistrationChanged?.Invoke(key,true);
        }
        public void RemoveHotkey(VHotkeyInfo key) {if(registered.Remove(key))RegistrationChanged?.Invoke(key,false);}
        public bool Invoke(VHotkeyInfo key)
        {
            if(!registered.Contains(key)||!key.Enabled)return false;
            bool eat=key.Fire();
            if(!eat)HotkeyHit?.Invoke(key,ref eat);
            return eat;
        }
        public bool PreFilterMessage(ref Message message)
        {
            if((message.Msg!=256&&message.Msg!=260)||(message.LParam.ToInt64()&(1L<<30))!=0)return false;
            var control=Control.FromChildHandle(message.HWnd);
            if(control==null||control is TextBoxBase||control is ComboBox)return false;
            var shortcut=(Keys)message.WParam.ToInt32()|Control.ModifierKeys;
            var match=registered.FirstOrDefault(k=>k.Enabled&&k.Shortcut==shortcut);
            return match!=null&&Invoke(match);
        }
    }
}

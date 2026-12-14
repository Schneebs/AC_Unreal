using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Windows.Forms;
using VirindiHotkeySystem;

// Only named bindings and user-selected chords cross the private pipes.
// The owner continues to receive its own shortcut on its own focused window.
internal sealed class PluginKeyBindings : IDisposable,IMessageFilter
{
    readonly string ownerName;
    readonly Dictionary<int,VHotkeyInfo> owned=new Dictionary<int,VHotkeyInfo>();
    readonly Dictionary<string,RemoteKey> remote=new Dictionary<string,RemoteKey>();
    readonly HashSet<object> addedToEditor=new HashSet<object>();
    int next;
    readonly VHotkeySystem local=VHotkeySystem.Instance;
    readonly object editor;
    readonly Type keyType;
    readonly MethodInfo find,add,remove;
    readonly PropertyInfo virtualKey,altState,controlState,shiftState;
    readonly Timer timer;

    sealed class RemoteKey
    {
        internal object Key;
        internal int Last=-1;
    }

    internal PluginKeyBindings(Assembly plugin,bool hotkeyEditor)
    {
        ownerName=plugin.GetName().Name;
        if(!hotkeyEditor)
        {
            local.RegistrationChanged+=Registration;
            foreach(var key in local.Registered)Registration(key,true);
            return;
        }
        // Bind the public methods on the original editor that the user started.
        var type=plugin.GetType("VirindiHotkeySystem.VHotkeySystem",true);
        keyType=plugin.GetType("VirindiHotkeySystem.VHotkeyInfo",true);
        virtualKey=keyType.GetProperty("VirtualKey");
        altState=keyType.GetProperty("AltState");
        controlState=keyType.GetProperty("ControlState");
        shiftState=keyType.GetProperty("ShiftState");
        editor=type.GetProperty("InstanceReal").GetValue(null,null);
        find=type.GetMethod("GetHotkeyByName",new[]{typeof(string),typeof(string)});
        add=type.GetMethod("AddHotkey",new[]{keyType});
        remove=type.GetMethod("RemoveHotkey",new[]{keyType});
        if(editor==null || find==null || add==null || remove==null || virtualKey==null || altState==null || controlState==null || shiftState==null)
            throw new NotSupportedException("Incompatible Virindi Hotkey System binding service.");
        timer=new Timer {Interval=250};
        timer.Tick+=(s,e)=>PublishChanges();
        timer.Start();
        Application.AddMessageFilter(this);
    }

    public bool PreFilterMessage(ref Message message)
    {
        if(message.Msg!=256 && message.Msg!=257 && message.Msg!=260 && message.Msg!=261)return false;
        var control=Control.FromChildHandle(message.HWnd);
        if(control==null || control is TextBoxBase || control is ComboBox)return false;
        var form=control.FindForm();
        if(form==null || !VirindiViewService.Service.Views.Any(v=>v.Visible && v.Window==form))return false;
        return Decal.Adapter.CoreManager.Current.DispatchKey((short)message.Msg,message.WParam.ToInt32(),message.LParam.ToInt32());
    }

    static string Encode(string text){return Convert.ToBase64String(Encoding.UTF8.GetBytes(text??""));}
    void Registration(VHotkeyInfo key,bool added)
    {
        if(added)
        {
            if(owned.Count>=128)return;
            owned.Add(++next,key);
            string group=key.AssemblyName;
            DecalHost.Output.WriteLine("KEYADD\t"+next+"\t"+Encode(String.IsNullOrEmpty(group)?ownerName:group)+"\t"+Encode(key.HotkeyName)+"\t"+
                Encode(key.Description)+"\t"+(int)key.DefaultShortcut+"\t"+(key.Enabled?"1":"0"));
            return;
        }
        int id=0;
        foreach(var pair in owned)if(pair.Value==key){id=pair.Key;break;}
        if(owned.Remove(id))DecalHost.Output.WriteLine("KEYDROP\t"+id);
    }

    internal void Receive(string[] fields)
    {
        if(fields.Length<2)return;
        string token=fields[1];
        if(editor==null)
        {
            if(fields[0]=="CHORD" && fields.Length==3 && int.TryParse(token,out int id) &&
               int.TryParse(fields[2],out int chord) && owned.TryGetValue(id,out var key))key.SetShortcut((Keys)chord);
            return;
        }
        if(fields[0]=="UNBIND" && remote.TryGetValue(token,out var old))
        {
            remote.Remove(token);
            if(!remote.Values.Any(entry=>ReferenceEquals(entry.Key,old.Key)) && addedToEditor.Remove(old.Key))
                remove.Invoke(editor,new[]{old.Key});
            return;
        }
        if(fields[0]!="BIND" || fields.Length!=7 || remote.ContainsKey(token) || remote.Count>=512)return;
        string group=DecalHost.Decode(fields[2]),name=DecalHost.Decode(fields[3]);
        // The original editor has one entry per group and name. Old and new
        // registration tokens can overlap during a refresh or plugin restart.
        var instance=find.Invoke(editor,new[]{group,name});
        if(instance==null)
        {
            var shortcut=(Keys)int.Parse(fields[5]);
            instance=Activator.CreateInstance(keyType,group,fields[6]=="1",name,DecalHost.Decode(fields[4]),
                (int)(shortcut&Keys.KeyCode),(shortcut&Keys.Alt)!=0,(shortcut&Keys.Control)!=0,(shortcut&Keys.Shift)!=0);
            add.Invoke(editor,new[]{instance});
            addedToEditor.Add(instance);
        }
        remote.Add(token,new RemoteKey {Key=instance});
        PublishChanges();
    }

    void PublishChanges()
    {
        foreach(var pair in remote)
        {
            var entry=pair.Value;
            int code=(int)virtualKey.GetValue(entry.Key,null);
            if(code<0 || code>255)continue;
            if((bool)altState.GetValue(entry.Key,null))code|=(int)Keys.Alt;
            if((bool)controlState.GetValue(entry.Key,null))code|=(int)Keys.Control;
            if((bool)shiftState.GetValue(entry.Key,null))code|=(int)Keys.Shift;
            if(code==entry.Last)continue;
            entry.Last=code;
            DecalHost.Output.WriteLine("KEYSET\t"+pair.Key+"\t"+code);
        }
    }

    public void Dispose()
    {
        local.RegistrationChanged-=Registration;
        if(timer!=null)
        {
            Application.RemoveMessageFilter(this);
            timer.Dispose();
            foreach(var key in addedToEditor)remove.Invoke(editor,new[]{key});
            addedToEditor.Clear();
            remote.Clear();
        }
    }
}

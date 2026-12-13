using System;
using System.Collections;
using System.Drawing;
using System.Linq;
using System.Reflection;
using VirindiViewService;
using VirindiViewService.Controls;

// Keep the original HUD class, callbacks and artwork. Its retail ShowInBar=false
// remains intact; this launcher is the game's additional way to open that HUD.
internal static class HudsRemote
{
    internal const int BarId=int.MinValue+1;
    internal const string Title="VT MiniRemote";
    static ACImage icon;
    internal static bool Available {get{return Service.Plugin?.GetName().Name==SharedPlugins.Huds;}}
    internal static ACImage Icon
    {
        get
        {
            if(icon==null)using(var stream=Service.Plugin.GetManifestResourceStream("VirindiHUDs.tanklogo.png"))
                if(stream!=null)using(var bitmap=new Bitmap(stream))icon=new ACImage(bitmap);
            return icon;
        }
    }
    internal static void Toggle()
    {
        var view=Service.Views.FirstOrDefault(v=>v.Title==Title);
        if(view!=null){view.Visible=!view.Visible;return;}
        var core=Service.Plugin.GetType("VirindiHUDs.PluginCore");
        var instance=core.GetField("Instance").GetValue(null);
        if(instance==null)return;
        // Use the plugin's own chooser callback, including its saved enabled flag.
        foreach(var field in core.GetFields(BindingFlags.Static|BindingFlags.NonPublic|BindingFlags.Public))
            if(field.GetValue(null) is HudList choices)
                for(int i=0;i<choices.RowCount;i++)
                    if(choices.ColumnCount>=2&&choices[i][1] is HudStaticText label&&label.Text==Title&&choices[i][0] is HudCheckBox check)
                    {
                        if(!check.Checked)choices.Choose(i,0);
                        view=Service.Views.FirstOrDefault(v=>v.Title==Title);
                        if(view!=null){view.Icon=Icon;view.Visible=true;}return;
                    }
        // Locate the original HUD by its public interface instead of depending
        // on an obfuscated class or field name in a particular HUDs build.
        foreach(var field in core.GetFields(BindingFlags.Instance|BindingFlags.NonPublic))
        {
            if(!(field.GetValue(instance) is IList list))continue;
            foreach(var hud in list)
            foreach(var api in hud.GetType().GetInterfaces())
            {
                var name=api.GetMethods().FirstOrDefault(m=>m.ReturnType==typeof(string)&&m.GetParameters().Length==0);
                var enable=api.GetMethods().FirstOrDefault(m=>m.ReturnType==typeof(void)&&m.GetParameters().Length==1&&m.GetParameters()[0].ParameterType==typeof(bool));
                if(name==null||enable==null||(string)name.Invoke(hud,null)!=Title)continue;
                enable.Invoke(hud,new object[]{true});
                view=Service.Views.FirstOrDefault(v=>v.Title==Title);
                if(view!=null){view.Icon=Icon;view.Visible=true;}
                return;
            }
        }
        DecalHost.Display("Enter the world to open VT MiniRemote.");
    }
}

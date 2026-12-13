using System;
using System.Collections.Generic;
using System.Drawing;
using Decal.Adapter;
using VirindiViewService;
using VirindiViewService.Controls;

// Each hosted DLL runs in its own process. Report peer chat filtering as
// offline so plugins can choose their own normal Decal chat fallback.
namespace VCS5
{
    public class PluginCore
    {
        public static readonly PluginCore Instance=new PluginCore();
        public static bool Running {get{return false;}}
        public void FilterOutputText(string text,int window,int color){DecalHost.Display(text);}
    }
    public static class Presets
    {
        public static void RegisterPreset(string source,string name,string description)
        {
            Companion.Unsupported("shared VCS5 presets");
        }
        public static void FilterOutputPreset(string source,string name,string message,int color,int[] windows){DecalHost.Display(message);}
    }
}

namespace VirindiHUDs.UIs
{
    public static class StatusModel
    {
        static HudList list;
        static HudView view;
        static readonly Dictionary<Tuple<string,string>,int> rows=new Dictionary<Tuple<string,string>,int>();
        public static void UpdateEntry(string plugin,string name,string value){UpdateEntry(plugin,name,value,Color.White);}
        public static void UpdateEntry(string plugin,string name,string value,Color color)
        {
            if(view==null)
            {
                list=new HudList();
                list.AddColumn(typeof(HudStaticText),130,"Plugin");
                list.AddColumn(typeof(HudStaticText),120,"Status");
                list.AddColumn(typeof(HudStaticText),160,"Value");
                var group=new ControlGroup {HeadControl=list};
                view=new HudView(new ViewProperties {Title="Plugin status",Width=420,Height=180},group);
            }
            var key=Tuple.Create(plugin,name);
            if(!rows.TryGetValue(key,out var index))
            {
                rows[key]=index=list.RowCount;
                var row=list.AddRow();
                ((HudStaticText)row[0]).Text=plugin;
                ((HudStaticText)row[1]).Text=name;
            }
            var field=(HudStaticText)list[index][2];
            field.Text=value;
            field.TextColor=color;
        }
    }

    public interface IArrowTarget {}
    public class ArrowTarget : IArrowTarget
    {
        internal int Id;
        public static ArrowTarget FromObject(string plugin,int id){return new ArrowTarget {Id=id};}
    }
    public static class ArrowPointerTracker
    {
        static HudView view;
        static HudStaticText label;
        static ArrowTarget target;
        public static void SetPointer(IArrowTarget next)
        {
            target=next as ArrowTarget;
            if(target==null){if(view!=null)view.Visible=false;return;}
            if(view==null)
            {
                label=new HudStaticText();
                view=new HudView(new ViewProperties {Title="Target direction",Width=280,Height=70},new ControlGroup {HeadControl=label});
                Companion.Frame+=Refresh;
            }
            Refresh();
            view.Visible=true;
        }
        static void Refresh()
        {
            if(target==null)return;
            var core=CoreManager.Current;
            var obj=core.WorldFilter[target.Id];
            var here=core.WorldFilter[core.CharacterFilter.Id]?.Coordinates();
            var there=obj?.Coordinates();
            if(here==null || there==null){label.Text="Target is out of range";return;}
            double east=there.EastWest-here.EastWest,north=there.NorthSouth-here.NorthSouth;
            var bearing=(Math.Atan2(east,north)*180/Math.PI+360)%360;
            label.Text=String.Format("{0}   {1:0}°   {2:0} m",obj.Name,bearing,Math.Sqrt(east*east+north*north)*240);
        }
    }
}

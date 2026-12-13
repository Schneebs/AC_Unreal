using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Text;
using VirindiViewService;

// Window ids belong to this helper process. Positive ids are views, negative
// ids are HudBar registrations whose click event is owned by the plugin.
internal sealed class PluginToolbar : IDisposable
{
    Dictionary<int,string> sent=new Dictionary<int,string>();
    bool dirty=true;
    readonly System.Windows.Forms.Timer timer=new System.Windows.Forms.Timer {Interval=100};

    internal PluginToolbar()
    {
        Service.ViewsChanged+=Changed;
        timer.Tick+=(s,e)=>Flush();
        if(!Service.Headless && Companion.WindowHandle!=IntPtr.Zero)timer.Start();
        Flush();
    }

    void Changed() { dirty=true; }
    public void Dispose() { timer.Dispose(); Service.ViewsChanged-=Changed; }

    internal void Activate(string value)
    {
        int id;
        if(!int.TryParse(value,out id))return;
        if(id==HudsRemote.BarId&&HudsRemote.Available){HudsRemote.Toggle();return;}
        if(id==0){Companion.ShowLauncher();return;}
        if(id<0){Service.HudBarInstance.Click(-id);return;}
        var view=Service.Views.FirstOrDefault(v=>v.ToolbarId==id && v.ShowInBar);
        if(view!=null)view.Visible=!view.Visible;
    }

    internal static string Art(ACImage icon)
    {
        if(icon==null)return "-";
        if(icon.ToolbarBitmap==null)return icon.PortalImageID>0?icon.PortalImageID.ToString(System.Globalization.CultureInfo.InvariantCulture):"-";
        // The bar protocol uses a square slot. Letterbox rectangular source images.
        using(var small=new Bitmap(32,32))
        {
            var size=Fit(icon.ToolbarBitmap.Size,32,true);
            using(var g=Graphics.FromImage(small))
                g.DrawImage(icon.ToolbarBitmap,(32-size.Width)/2,(32-size.Height)/2,size.Width,size.Height);
            return "@"+Pixels(small);
        }
    }

    static Size Fit(Size source,int limit,bool enlarge)
    {
        double scale=(double)limit/Math.Max(source.Width,source.Height);
        if(!enlarge)scale=Math.Min(1,scale);
        return new Size(Math.Max(1,(int)Math.Round(source.Width*scale)),Math.Max(1,(int)Math.Round(source.Height*scale)));
    }

    internal static string ViewArt(ACImage image)
    {
        if(image.ToolbarBitmap==null)return Art(image);
        var size=Fit(image.ToolbarBitmap.Size,128,false);
        using(var bitmap=new Bitmap(image.ToolbarBitmap,size))
            return "@"+size.Width+"x"+size.Height+":"+Pixels(bitmap);
    }

    static string Pixels(Bitmap bitmap)
    {
        var pixels=new byte[bitmap.Width*bitmap.Height*4];
        int i=0;
        for(int y=0;y<bitmap.Height;y++)
            for(int x=0;x<bitmap.Width;x++)
            {
                var c=bitmap.GetPixel(x,y);
                pixels[i++]=c.B;pixels[i++]=c.G;pixels[i++]=c.R;pixels[i++]=c.A;
            }
        return Convert.ToBase64String(pixels);
    }

    void Add(Dictionary<int,string> next,int id,string title,ACImage icon)
    {
        if(String.IsNullOrWhiteSpace(title))title="Plugin";
        if(title.Length>160)title=title.Substring(0,160);
        string art;
        try { art=Art(icon); }
        catch(ArgumentException) { art="-"; } // The plugin may already have disposed its bitmap.
        catch(System.Runtime.InteropServices.ExternalException) { art="-"; }
        next.Add(id,Convert.ToBase64String(Encoding.UTF8.GetBytes(title))+"\t"+art);
    }

    internal void Flush()
    {
        if(!dirty)return;
        dirty=false;
        var next=new Dictionary<int,string>();
        if(HudsRemote.Available)Add(next,HudsRemote.BarId,HudsRemote.Title,HudsRemote.Icon);
        foreach(var v in Service.Views.Where(v=>v.ShowInBar).Take(128))Add(next,v.ToolbarId,v.Title,v.Icon);
        foreach(var item in Service.HudBarInstance.Items.Take(128-next.Count))
            Add(next,-item.Key,item.Value.EntryName,item.Value.icon);
        foreach(var id in sent.Keys.Where(id=>!next.ContainsKey(id)))DecalHost.Output.WriteLine("UNBAR\t"+id);
        foreach(var item in next)
        {
            string old;
            if(!sent.TryGetValue(item.Key,out old) || old!=item.Value)DecalHost.Output.WriteLine("BAR\t"+item.Key+"\t"+item.Value);
        }
        sent=next;
    }
}

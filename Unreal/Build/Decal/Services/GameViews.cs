using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Decal.Adapter.Wrappers;
using VirindiViewService;
using VirindiViewService.Controls;

// The plugin owns its control tree and callbacks. The game owns presentation.
// Publish only on a game request, and only transfer changed visible views.
internal sealed class GameViews
{
    readonly JavaScriptSerializer json=new JavaScriptSerializer {MaxJsonLength=4*1024*1024};
    readonly Dictionary<int,int> activation=new Dictionary<int,int>();
    readonly Dictionary<int,string> sent=new Dictionary<int,string>();
    readonly Dictionary<int,Dictionary<int,HudControl>> active=new Dictionary<int,Dictionary<int,HudControl>>();
    readonly ConditionalWeakTable<ACImage,string> icons=new ConditionalWeakTable<ACImage,string>();
    sealed class PaintCache {internal int Revision=-1;internal string Pixels;internal byte[] LastRaster;}
    readonly ConditionalWeakTable<HudControl,PaintCache> drawings=new ConditionalWeakTable<HudControl,PaintCache>();
    sealed class TextureHud
    {
        internal readonly int Id=Hud.AllocateSurfaceId();
        internal readonly PaintCache Paint=new PaintCache();
        internal int PortalRevision=-1,Alpha,Priority;
        internal Point Location;
    }
    readonly ConditionalWeakTable<DxHud,TextureHud> textures=new ConditionalWeakTable<DxHud,TextureHud>();
    int hudListRevision;
    readonly Dictionary<int,Point> pressed=new Dictionary<int,Point>();

    readonly SavedVvsSkins settings;
    sealed class WindowTheme {internal int Activation;internal VvsSkin Skin;internal Size InitialSize,ExtraSize,ResizeInput;}
    readonly ConditionalWeakTable<HudView,WindowTheme> skins=new ConditionalWeakTable<HudView,WindowTheme>();
    VvsSkin Theme(HudView view)
    {
        var saved=skins.GetOrCreateValue(view);
        if(saved.Skin==null||saved.Activation!=view.Activation)
        {
            saved.Skin=settings.Resolve(Service.Plugin.GetName().Name,view.WindowKey);
            saved.Activation=view.Activation;
            if(sent.ContainsKey(view.ToolbarId))sent[view.ToolbarId]=null;
        }
        return saved.Skin;
    }
    internal GameViews(SavedVvsSkins settings)
    {
        this.settings=settings;
        Service.ThemeValues=view=>Theme(view).Values;
        Service.ThemeFill=(view,target,name,rect)=>Theme(view).Paint(target,name,rect);
        Service.SavedClientSize=view=>settings.ReadSize(Service.Plugin.GetName().Name+":"+view.WindowKey);
        Service.PortalBitmap=id=>VvsArtwork.Raw(id)??HudRenderTarget.PortalBitmap(id);
    }

    string Art(ACImage image)
    {
        if(image==null)return "-";
        return icons.GetValue(image,entry=>{
            if(entry.NoBorder||entry.HasBorderTint||entry.Highlight!=ACImage.eACIconHighlight.None)
                using(var bitmap=VvsArtwork.Decorated(entry,settings.Library))
                    if(bitmap!=null){var decorated=new ACImage(bitmap);try{return PluginToolbar.ViewArt(decorated);}finally{decorated.Bitmap.Dispose();}}
            return PluginToolbar.ViewArt(entry);
        });
    }
    static string Text(string value){return value==null?"":value.Length>4096?value.Substring(0,4096):value;}

    static void Appearance(HudControl control,Dictionary<string,object> row)
    {
        if(control.Ink.HasValue)row["ink"]=control.Ink.Value.ToArgb();
        if(control.FaceColor.HasValue)row["fill"]=control.FaceColor.Value.ToArgb();
        if(!String.IsNullOrWhiteSpace(control.FaceName))row["font"]=Text(control.FaceName);
        if(control.PointSize>0)row["points"]=control.PointSize;
        if(control.Bold)row["bold"]=true;
        if(control.Italic)row["italic"]=true;
        if(control.Alignment!=0)row["align"]=control.Alignment;
        if(control.BackgroundImageId>0)row["backArt"]=control.BackgroundImageId.ToString();
    }

    void Collect(VvsSkin skin,HudControl c,Rectangle r,Rectangle parentClip,List<Dictionary<string,object>> rows,Dictionary<int,HudControl> controls)
    {
        if(c==null||!c.Visible||c.Widget.IsDisposed||r.Width<=0||r.Height<=0||controls.Count>=2048||controls.ContainsKey(c.ViewControlId))return;
        var clip=Rectangle.Intersect(r,parentClip);
        if(clip.Width<=0||clip.Height<=0)return;
        controls.Add(c.ViewControlId,c);
        c.Displayed(true);
        var w=c.Widget;
        var row=new Dictionary<string,object>{
            {"id",c.ViewControlId},{"x",r.X},{"y",r.Y},{"w",r.Width},{"h",r.Height},
            {"text",Text(w.Text)},{"name",Text(c.Name)},{"tip",Text(c.Tooltip)},{"enabled",w.Enabled}
        };
        if(w.Tag is IClassicButton || w.Tag is TextBoxWrapper || w.Tag is ChoiceWrapper)row["classic"]=true;
        if(clip!=r)row["clip"]=new[]{clip.X,clip.Y,clip.Width,clip.Height};
        Appearance(c,row);
        if(c is HudEmulator || c.CustomDraw)
        {
            var bitmap=c.CanDraw?c.Render(r):null;
            if(bitmap!=null)
            {
                var cached=drawings.GetOrCreateValue(c);
                if(cached.Revision!=c.Revision){cached.Pixels=DrawingPixels(bitmap,cached);cached.Revision=c.Revision;}
                row["kind"]="canvas";row["pixels"]=cached.Pixels;row["bw"]=bitmap.Width;row["bh"]=bitmap.Height;rows.Add(row);
            }
            return;
        }
        if(c is HudConsole chat)
        {
            skin.TextStyle(row,"ViewText","ConsoleTextFontFace","ConsoleTextFontSize");
            row["kind"]="chat";row["lines"]=chat.Lines.Select(line=>new {text=line.Text,markup=line.Markup,color=line.Color}).ToArray();rows.Add(row);return;
        }
        if(c is HudFixedLayout)
        {
            var layout=(HudFixedLayout)c;
            if(layout.Image!=null||layout.HasClickHandler||row.ContainsKey("fill")||row.ContainsKey("backArt"))
            {
                row["kind"]=layout.HasClickHandler?"hit":"panel";row["art"]=Art(layout.Image);rows.Add(row);
            }
            foreach(var child in c.Group.ChildrenOf(c))
            {
                Collect(skin,child,child.BoundsWithin(r),clip,rows,controls);
            }
            return;
        }
        if(c is HudTabView tabs)
        {
            var pages=((TabControl)w).TabPages;
            var labels=pages.Cast<TabPage>().Select(p=>Text(p.Text)).ToArray();
            row["kind"]="tabs";row["items"]=labels;row["index"]=tabs.CurrentTab;
            row["textWidths"]=labels.Select((label,i)=>skin.TabTextWidth(label,i==tabs.CurrentTab)).ToArray();
            int header=tabs.HeaderHeight;
            row["h"]=header;
            row.Remove("clip");
            var tabBounds=new Rectangle(r.X,r.Y,r.Width,header);
            var tabClip=Rectangle.Intersect(clip,tabBounds);
            if(tabClip.Width>0&&tabClip.Height>0)
            {
                if(tabClip!=tabBounds)row["clip"]=new[]{tabClip.X,tabClip.Y,tabClip.Width,tabClip.Height};
                rows.Add(row);
            }
            if(tabs.CurrentTab<labels.Length)
                Collect(skin,tabs[tabs.CurrentTab],tabs.PageBounds(r),clip,rows,controls);
            return;
        }
        if(c is HudList list)
        {
            row["kind"]="list";
            if(c.RowHeight>0)row["rowHeight"]=c.RowHeight;
            var data=new List<object>();
            var widths=((ListView)w).Columns.Cast<ColumnHeader>().Select(col=>col.Width).ToArray();
            row["widths"]=widths;
            row["gap"]=list.WPadding;
            row["inset"]=list.WPaddingOuter;
            for(int i=0;i<Math.Min(2048,list.RowCount);i++)
            {
                var cells=new List<object>();
                for(int j=0;j<list.ColumnCount;j++)
                {
                    var cell=list[i][j];
                    var content=new Dictionary<string,object>{{"text",Text(cell.Caption)},{"art",Art((cell as HudPictureBox)?.Image)}};
                    if(cell is HudCheckBox mark)content["on"]=mark.Checked;
                    Appearance(cell,content);
                    skin.TextStyle(content,"ListText");
                    cells.Add(content);
                }
                data.Add(cells);
            }
            row["rows"]=data;
        }
        else if(c is HudCombo combo)
        {
            row["kind"]="choice";row["index"]=combo.Current;
            row["items"]=Enumerable.Range(0,combo.Count).Select(i=>Text(combo[i].Caption)).ToArray();
        }
        else if(c is HudCheckBox check){row["kind"]="check";row["on"]=check.Checked;}
        else if(c is HudTextBox box){row["kind"]="edit";row["art"]=Art(box.Image);}
        else if(c is HudProgressBar progress)
        {
            row["kind"]="progress";row["min"]=progress.Min;row["max"]=progress.Max;row["value"]=progress.Position;
            row["drawText"]=progress.DrawText;
            if(progress.EmptyArt!=null)row["backArt"]=Art(progress.EmptyArt);
            if(progress.FilledArt!=null)row["filledArt"]=Art(progress.FilledArt);
            if(progress.Filled.HasValue)row["progressInk"]=progress.Filled.Value.ToArgb();
            if(progress.BorderColor.HasValue)row["edge"]=progress.BorderColor.Value.ToArgb();
            row["edgeWidth"]=progress.BorderWidth;
        }
        else if(c is LinearPositionControl slider && w is TrackBar)
        {row["kind"]="slider";row["min"]=slider.Min;row["max"]=slider.Max;row["value"]=slider.Position;}
        else if(c is HudImageButton image)
        {
            row["kind"]="button";row["art"]=Art(image.Image_Up);
            row["base"]=Art(image.Image_Background);row["base2"]=Art(image.Image_Background2);
            row["pressed"]=Art(image.Image_Up_Pressing);
        }
        else if(c is HudButton || c is HudPictureBox)
        {
            row["kind"]=c is HudButton?"button":"picture";row["bevel"]=c is HudButton;row["art"]=Art(((HudPictureBox)c).Image);
            if(c is HudButton button && button.OverlayImage!=null)
            {
                var area=button.OverlayImageRectangle;
                row["overlayArt"]=Art(button.OverlayImage);
                row["overlayX"]=area.X;row["overlayY"]=area.Y;row["overlayW"]=area.Width;row["overlayH"]=area.Height;
            }
        }
        else row["kind"]=c.HasClickHandler?"hit":"label";
        if(c is HudTextBox)skin.TextStyle(row,"TextBoxForeground","TextBoxTextFontFace","TextBoxTextFontSize");
        else skin.TextStyle(row,c is HudCheckBox?"CheckBoxText":c is HudButton?"ButtonText":c is HudCombo?"ListText":"ViewText");
        rows.Add(row);
    }

    void Send(int id,string data,VvsSkin skin=null)
    {
        bool hadFrame=sent.TryGetValue(id,out var previous)&&previous!=null;
        if(hadFrame&&previous==data)return;
        sent[id]=data;
        if(skin!=null&&!hadFrame)data=data.Substring(0,data.Length-1)+",\"skin\":"+skin.QuotedWire+"}";
        var wire=Convert.ToBase64String(Encoding.UTF8.GetBytes(data));
        for(int i=0;i<wire.Length;i+=12000)
            DecalHost.Output.WriteLine("VIEWPART\t"+id+"\t"+wire.Substring(i,Math.Min(12000,wire.Length-i)));
        DecalHost.Output.WriteLine("VIEWSHOW\t"+id);
    }

    // The HUD plugin is stopped between characters. Its old controls can be
    // disposed before another frame arrives, so retire the published IDs
    // directly without walking the old control tree or waiting for a repaint.
    internal void EndSession()
    {
        foreach(int id in sent.Keys)DecalHost.Output.WriteLine("VIEWHIDE\t"+id);
        sent.Clear();
        active.Clear();
        activation.Clear();
        pressed.Clear();
    }

    internal void Publish()
    {
        var seen=new HashSet<int>();
        var previousControls=active.Values.SelectMany(tree=>tree.Values).Distinct().ToArray();
        var displayed=new HashSet<HudControl>();
        foreach(var view in Service.Views.Where(v=>v.Visible).Take(64).ToArray())
        {
            int id=view.ToolbarId;
            var controls=new Dictionary<int,HudControl>();
            var rows=new List<Dictionary<string,object>>();
            var skin=Theme(view);
            var client=new Rectangle(Point.Empty,view.ClientArea);
            Collect(skin,view.Controls.HeadControl,client,client,rows,controls);
            foreach(var control in controls.Values)displayed.Add(control);
            var buttons=new List<object>();
            foreach(var button in view.WindowButtons.Where(b=>b.Visible).OrderBy(b=>b.ZOrder))
            {controls[button.Control.ViewControlId]=button.Control;displayed.Add(button.Control);buttons.Add(new {id=button.Control.ViewControlId,art=Art(button.UpImage),pressed=Art(button.DownImage),tip=button.Tooltip,enabled=button.Enabled});}
            var window=skins.GetOrCreateValue(view);
            var authored=view.ClientArea;
            // vTank reserves an 80px description plus unused bottom padding.
            // Keep its help text when selected, without an empty permanent footer.
            bool compact=Service.Plugin.GetName().Name=="uTank2" &&
                rows.Any(r=>(string)r["name"]=="lOptionList")&&rows.Any(r=>(string)r["name"]=="lFilterList")&&
                rows.Any(r=>(string)r["name"]=="txtInfo");
            if(compact)
            {
                rows.RemoveAll(r=>(string)r["name"]=="txtInfo"&&String.IsNullOrWhiteSpace((string)r["text"]));
                authored.Height=rows.Max(r=>(int)r["y"]+(int)r["h"])+4;
                window.ExtraSize=new Size(Math.Max(0,window.ResizeInput.Width-authored.Width),Math.Max(0,window.ResizeInput.Height-authored.Height));
            }
            if(window.InitialSize.IsEmpty)window.InitialSize=authored;
            var size=authored+window.ExtraSize;
            if(!window.ExtraSize.IsEmpty)ExpandedViewLayout.Apply(rows,controls,window.ExtraSize);
            foreach(var row in rows)
                if((string)row["kind"]=="choice")row["menuHeight"]=Math.Max(450,size.Height);
            var minimum=view.UserResizeable?view.MinimumClientArea:authored;
            Send(id,json.Serialize(new {defaultW=window.InitialSize.Width,defaultH=window.InitialSize.Height,title=Text(view.Title),icon=Art(view.Icon),
                w=size.Width,h=size.Height,minW=minimum.Width,minH=minimum.Height,resizeW=window.ResizeInput.Width,resizeH=window.ResizeInput.Height,
                resizable=view.UserResizeable||view.Controls.HasDataControls,ghosted=view.Ghosted,clickThrough=view.ClickThrough,alpha=view.Alpha,
                priority=view.DrawPriority,canGhost=view.UserGhostable,canMinimize=view.UserMinimizable&&view.Theme.GetVal<bool>("ButtonCloseShow"),
                canAlpha=view.UserAlphaChangeable&&view.Theme.GetVal<bool>("ButtonAlphaShow"),showIcon=view.ShowIcon,buttons,controls=rows}),skin);
            seen.Add(id);
            active[id]=controls;
            if(!activation.TryGetValue(id,out var serial)||serial!=view.Activation)
            {
                activation[id]=view.Activation;
                DecalHost.Output.WriteLine("VIEWRAISE\t"+id);
            }
        }
        foreach(var hud in Hud.Active.Values.Take(32).ToArray())
        {
            if(hud.Lost)continue;
            bool first=!sent.ContainsKey(hud.SurfaceId);
            if(hud.Dirty || first)
            {
                var frame=hud.Frame(first);
                if(frame!=null)Send(hud.SurfaceId,json.Serialize(frame));
                hud.Dirty=false;
            }
            seen.Add(hud.SurfaceId);
        }
        if(DxHud.DrawList.Count!=0)PublishTextures(seen);
        foreach(var control in previousControls.Where(c=>!displayed.Contains(c)))control.Displayed(false);
        // Parents can inspect child OnScreenNow in this event (the chat HUD
        // resizes its editor this way). Finish the tree before notifying them.
        foreach(var control in displayed.Concat(previousControls).Distinct())control.NotifyDrawState();
        foreach(var id in sent.Keys.Where(id=>!seen.Contains(id)).ToArray())
        {
            DecalHost.Output.WriteLine("VIEWHIDE\t"+id);
            sent.Remove(id);active.Remove(id);activation.Remove(id);
        }
        DecalHost.Output.WriteLine("VIEWSEND");
    }

    void PublishTextures(HashSet<int> seen)
    {
        bool reordered=hudListRevision!=DxHud.ListRevision;
        hudListRevision=DxHud.ListRevision;
        foreach(var hud in DxHud.DrawList.Where(h=>h.Enabled && !h.Texture.IsDisposed).Take(32))
        {
            var frame=textures.GetOrCreateValue(hud);
            var texture=hud.Texture;
            bool first=!sent.ContainsKey(frame.Id);
            reordered|=first;
            seen.Add(frame.Id);
            bool repaint=frame.Paint.Revision!=texture.Revision || frame.PortalRevision!=Service.PortalRevision;
            if(first || repaint || frame.Location!=hud.Location || frame.Alpha!=hud.Alpha || frame.Priority!=hud.ZPriority)
            {
                double scale=Math.Min(1,512.0/Math.Max(texture.Width,texture.Height));
                int width=Math.Max(1,(int)(texture.Width*scale)),height=Math.Max(1,(int)(texture.Height*scale));
                if(repaint)
                {
                    texture.ResolveImages();
                    if(scale==1)frame.Paint.Pixels=DrawingPixels(texture.Bitmap,frame.Paint);
                    else using(var small=new Bitmap(texture.Bitmap,width,height))
                        frame.Paint.Pixels=DrawingPixels(small,frame.Paint);
                    frame.Paint.Revision=texture.Revision;
                    frame.PortalRevision=Service.PortalRevision;
                }
                frame.Location=hud.Location;
                frame.Alpha=hud.Alpha;
                frame.Priority=hud.ZPriority;
                Send(frame.Id,json.Serialize(new {title="VVS HUD",w=texture.Width,h=texture.Height,
                    x=hud.Location.X,y=hud.Location.Y,bw=width,bh=height,alpha=Math.Max(0,Math.Min(255,hud.Alpha)),
                    priority=hud.ZPriority,clickThrough=true,pixels=frame.Paint.Pixels}));
            }
            if(reordered)DecalHost.Output.WriteLine("VIEWRAISE\t"+frame.Id);
        }
    }
    static string DrawingPixels(Bitmap bitmap,PaintCache cached)
    {
        var data=bitmap.LockBits(new Rectangle(Point.Empty,bitmap.Size),System.Drawing.Imaging.ImageLockMode.ReadOnly,System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        try
        {
            int stride=bitmap.Width*4,length=stride*bitmap.Height;
            // A VVS draw callback may produce exactly its previous image. Keep
            // small canvases for a byte comparison before copying and compressing.
            bool keep=data.Stride==stride && length<=256*1024;
            var previous=cached.LastRaster;
            if(keep && previous!=null && previous.Length==length && cached.Pixels!=null &&
                Hud.memcmp(data.Scan0,previous,(UIntPtr)(uint)length)==0)return cached.Pixels;
            var bytes=keep && previous!=null && previous.Length==length?previous:new byte[length];
            cached.LastRaster=null;
            if(data.Stride==stride)System.Runtime.InteropServices.Marshal.Copy(data.Scan0,bytes,0,length);
            else for(int y=0;y<bitmap.Height;y++)System.Runtime.InteropServices.Marshal.Copy(IntPtr.Add(data.Scan0,y*data.Stride),bytes,y*stride,stride);
            using(var output=new System.IO.MemoryStream())
            {
                using(var gzip=new System.IO.Compression.GZipStream(output,System.IO.Compression.CompressionMode.Compress,true))gzip.Write(bytes,0,length);
                string pixels=Convert.ToBase64String(output.ToArray());
                if(keep)cached.LastRaster=bytes;
                return pixels;
            }
        }
        finally{bitmap.UnlockBits(data);}
    }
    internal void Input(string[] f)
    {
        if(f.Length<4||!int.TryParse(f[1],out var id)||!int.TryParse(f[2],out var key))return;
        if(id<0)
        {
            if(Hud.Active.TryGetValue(id,out var hud))hud.Input(f);
            return;
        }
        var view=Service.Views.FirstOrDefault(v=>v.ToolbarId==id&&v.Visible);
        if(view==null)return;
        if(f[3]=="raise"){view.BringForward();return;}
        if(key==0 && f[3]=="ghost" && f.Length==5 && view.UserGhostable){view.Ghosted=f[4]=="1";return;}
        if(key==0 && (f[3]=="alphaup"||f[3]=="alphadown"))
        {
            if(view.UserAlphaChangeable && view.Theme.GetVal<bool>("ButtonAlphaShow"))
                view.Alpha+=f[3]=="alphaup"?25:-25;
            return;
        }
        if(f[3]=="resize" && key==0 && (view.UserResizeable||view.Controls.HasDataControls) && f.Length==6 &&
            int.TryParse(f[4],out var width) && int.TryParse(f[5],out var height) &&
            width>0 && width<=8192 && height>0 && height<=8192)
        {
            // Give the plugin first use of the new size, including its resize callback and limits.
            var window=skins.GetOrCreateValue(view);
            window.ResizeInput=new Size(width,height);
            if(view.UserResizeable)
            {
                // A hidden WinForms form can report the requested ClientSize even when
                // MaximumSize capped the bounds seen by the plugin's Resize handler.
                var min=view.MinimumClientArea;
                var max=view.MaximumClientArea;
                view.ClientArea=new Size(Math.Max(min.Width,Math.Min(width,max.Width>0?max.Width:8192)),
                    Math.Max(min.Height,Math.Min(height,max.Height>0?max.Height:8192)));
            }
            window.ExtraSize=view.Controls.HasDataControls
                ? new Size(Math.Max(0,width-view.ClientArea.Width),Math.Max(0,height-view.ClientArea.Height)) : Size.Empty;
            return;
        }
        if(f[3]=="close"){view.Visible=false;return;}
        if(f[3]=="key" && key==0 && f.Length==6 && int.TryParse(f[5],out var chord) && chord>=0 && (chord&~0x700ff)==0)
        {
            bool down=f[4]=="1";
            var vk=chord&255;
            if(HudView.FocusControl?.Widget.FindForm()==view.Window && HudView.FocusControl.NotifyKey(down,vk))return;
            if(!Decal.Adapter.CoreManager.Current.DispatchKey((short)(down?256:257),vk,0) && down)
            {
                var keys=VirindiHotkeySystem.VHotkeySystem.Instance;
                foreach(var match in keys.Registered.Where(k=>k.Enabled && k.Shortcut==(Keys)chord))
                    if(keys.Invoke(match))break;
            }
            return;
        }
        if(!active.TryGetValue(id,out var tree)||!tree.TryGetValue(key,out var c)||c.Widget.IsDisposed||!c.Visible||!c.Widget.Enabled)return;
        for(var child=c;child.Parent!=null;child=child.Parent)
            if(!child.Parent.Visible || (child.Parent is HudTabView parent && parent[parent.CurrentTab]!=child))return;
        int n=f.Length==5 && int.TryParse(f[4],out var number)?number:-1;
        switch(f[3])
        {
            case "press":(c.Widget.Tag as IClassicButton)?.Press();break;
            case "cancel":(c.Widget.Tag as IClassicButton)?.Release(false);break;
            case "dropdown":(c.Widget.Tag as ChoiceWrapper)?.Open();break;
            case "focus":if(c.Widget.Tag is TextBoxWrapper)c.Focus(true);break;
            case "escape":
                if(c.Widget.Tag is TextBoxWrapper editor){editor.Finish(false);c.Focus(false);}
                break;
            case "link":
                if(c is HudConsole console && f.Length==5 && f[4].Length<=22000)console.ClickLink(DecalHost.Decode(f[4]));
                break;
            case "blur":c.Focus(false);break;
            case "pointer":
                if(f.Length!=9||!int.TryParse(f[5],out var px)||!int.TryParse(f[6],out var py)||!int.TryParse(f[8],out var wheel))break;
                var point=new Point(px,py);
                if(f[4]=="down")pressed[key]=point;
                if(!pressed.TryGetValue(key,out var initial))initial=point;
                var button=f[7]=="2"?ControlMouseEventArgs.MouseButton.Right:f[7]=="1"?ControlMouseEventArgs.MouseButton.Left:ControlMouseEventArgs.MouseButton.None;
                var kind=f[4]=="down"?ControlMouseEventArgs.MouseEventType.MouseDown:f[4]=="up"?ControlMouseEventArgs.MouseEventType.MouseUp:
                    f[4]=="wheel"?ControlMouseEventArgs.MouseEventType.MouseWheel:ControlMouseEventArgs.MouseEventType.MouseMove;
                if(c.CustomDraw)
                {
                    if(kind==ControlMouseEventArgs.MouseEventType.MouseMove){c.MouseMove(point);break;}
                    if(button==ControlMouseEventArgs.MouseButton.Left)
                    {
                        if(kind==ControlMouseEventArgs.MouseEventType.MouseDown){c.MouseDown(point);break;}
                        if(kind==ControlMouseEventArgs.MouseEventType.MouseUp&&pressed.Remove(key)){c.MouseUp(point,initial);break;}
                    }
                }
                c.Pointer(kind,point,initial,button,wheel);
                if(f[4]=="up")
                {if(pressed.Remove(key)&&c.ClipRegion.Contains(point))c.Pointer(ControlMouseEventArgs.MouseEventType.MouseHit,point,initial,button,0);}
                break;
            case "click":c.Activate();break;
            case "tab":if(c is HudTabView tabs)tabs.CurrentTab=n;break;
            case "choice":if(c is HudCombo combo)combo.Choose(n);break;
            case "slide":if(c is LinearPositionControl slider)slider.Slide(n);break;
            case "cell":if(c is HudList list && f.Length==6 && int.TryParse(f[4],out var row)&&int.TryParse(f[5],out var col))list.Choose(row,col);break;
            case "edit":case "enter":case "change":
                if(c is HudTextBox edit && f.Length==5 && f[4].Length<=24000)edit.Input(DecalHost.Decode(f[4]),f[3]=="enter");
                if(f[3]!="change" && c.Widget.Tag is TextBoxWrapper)c.Focus(false);
                break;
        }
    }
}

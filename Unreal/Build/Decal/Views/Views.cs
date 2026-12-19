using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Windows.Forms;
using System.Xml;
using System.Xml.Linq;
using VirindiViewService.Controls;

[assembly: InternalsVisibleTo("ACDecalHost")]

namespace VirindiViewService
{
    [Flags]
    public enum WriteTextFormats {None=0,Center=1,Right=2,VerticalCenter=4,Bottom=8,WordBreak=16,SingleLine=32,ExpandTabs=64,NoClip=256,RightToLeftReading=131072}
    public enum eConsoleColorClass { Default=0,SystemMessage=0,Magic=1,MyMeleeAttack=2,OtherMeleeAttack=3,MyTell=4,OtherTell=5,GlobalChat=6,AllegianceChat=7,FellowChat=8,OpenChat=9,OpenEmote=10,StatusError=11,StatRaised=12,RareFound=13,PluginMessage=96,PluginError=97,Link=98,Unknown=99 }
    public class HudViewDrawStyle
    {
        internal Func<IDictionary<string,object>> SavedValues;
        internal Action<IRenderTarget,string,Rectangle> PaintFill;
        public Color GetColor(string name){return GetVal<Color>(name);}
        public void FloodFill(IRenderTarget target,string name,Rectangle bounds)
        {if(bounds.Width>0&&bounds.Height>0)PaintFill?.Invoke(target,name,bounds);}
        public T GetVal<T>(string name)
        {
            object value;
            if(SavedValues?.Invoke()?.TryGetValue(name,out value)==true)
            {
                if(typeof(T)==typeof(Color)&&value is int argb)return (T)(object)Color.FromArgb(argb);
                if(typeof(T)==typeof(int)&&value is float number)return (T)(object)(int)number;
                if(value is T typed)return typed;
            }
            // Float defaults for queries with no installed theme value.
            if(typeof(T)==typeof(Color))
            {
                switch(name)
                {
                    case "Hint_ListTextSelectionColor":return (T)(object)Color.Purple;
                    case "TabTextFontColor_Selected":return (T)(object)Color.Goldenrod;
                    case "TabTextFontColor_Deselected":return (T)(object)Color.Gray;
                    case "DefaultTextFontShadowColor":return (T)(object)Color.Black;
                    default:return (T)(object)Color.White;
                }
            }
            if(typeof(T)==typeof(int))
            {
                if(name=="ViewTitleBar_Size"||name=="TabHeight")return (T)(object)16;
                if(name=="DefaultTextFontSize")return (T)(object)8;
                if(name=="DefaultTextFontWeight")return (T)(object)1;
                if(name.StartsWith("ViewBorder",StringComparison.Ordinal)&&name.Contains("_Size"))return (T)(object)5;
            }
            if(typeof(T)==typeof(string)&&(name=="DefaultTextFontFace"||name=="TextBoxTextFontFace"))
                return (T)(object)"Times New Roman";
            return default(T);
        }
    }
    public static class Service
    {
        public static bool Running { get { return true; } }
        public static HudBar.cHudBarHud HudBarInstance { get; } = new HudBar.cHudBarHud();
        internal static readonly HashSet<int> PortalImages=new HashSet<int>();
        internal static Func<int,Bitmap> PortalBitmap;
        internal static int PortalRevision;
        public static Rectangle MeasureText(string text,WriteTextFormats flags,string face,float size,int weight,bool italic,int shadowsize)
        {var r=DxTexture.Measure(text,flags,face,size,weight,italic,0);r.Width+=Math.Max(0,shadowsize);r.Height+=Math.Max(0,shadowsize);return r;}
        public static bool PortalBitmapExists(int id) { return id>0 && PortalImages.Contains(id<=65535?id|0x06000000:id); }
        public static Action<string> Output;
        public static Assembly Plugin;
        internal static Func<HudView,IDictionary<string,object>> ThemeValues;
        internal static Action<HudView,IRenderTarget,string,Rectangle> ThemeFill;
        internal static Func<HudView,Size> SavedClientSize;
        public static string PluginFile;
        public static bool Headless;
        public static readonly List<HudView> Views = new List<HudView>();
        public static event Action ViewsChanged;
        public static event EventHandler DeviceLost;
        internal static void ResetDevice(){DeviceLost?.Invoke(null,EventArgs.Empty);}
        internal static void Refresh() { ViewsChanged?.Invoke(); }
    }

    public class ACImage : IDisposable
    {
        public enum eACImageDrawOptions { Default=0,DrawStretch=0,DrawTiled=1 }
        [Flags] public enum eACIconHighlight {None=0,Enchanted=1,Healing=4,Mana=8,HeartyStamina=16,Fire=32,Lightning=64,Cold=128,Acid=256,Bludgeon=512,Slash=1024,Pierce=2048}
        internal Color Tint=Color.White;
        internal bool HasBorderTint;
        internal eACIconHighlight Highlight;
        internal eACImageDrawOptions Options;
        public int PortalImageID { get; private set; }
        internal Bitmap Bitmap;
        public Bitmap ToolbarBitmap { get { return Bitmap; } }
        public void Dispose(){Bitmap?.Dispose();Bitmap=null;}
        public ACImage() {}
        public ACImage(int id) { PortalImageID = id; }
        // Callers can release their bitmap and its backing resource stream as
        // soon as the SDK constructor returns.
        public ACImage(Bitmap image) { Bitmap = new Bitmap(image); }
        public ACImage(Color color) { Bitmap = new Bitmap(1,1); Bitmap.SetPixel(0,0,color); }
        public ACImage(int id, eACImageDrawOptions options) : this(id) {Options=options;}
        public ACImage(int id,bool noBorder,eACImageDrawOptions options):this(id|0x06000000,options){NoBorder=noBorder;}
        internal bool NoBorder;
        public ACImage(int id,Color tint,eACImageDrawOptions options):this(id,options){Tint=tint;HasBorderTint=true;}
        public ACImage(int id,eACIconHighlight highlight,eACImageDrawOptions options):this(id,options){Highlight=highlight;}
        [System.Runtime.InteropServices.DllImport("user32.dll",EntryPoint="LoadImageW")]
        static extern IntPtr LoadIconImage(IntPtr module,IntPtr resource,uint type,int width,int height,uint flags);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern bool DestroyIcon(IntPtr icon);
        [System.Runtime.InteropServices.DllImport("kernel32.dll",CharSet=System.Runtime.InteropServices.CharSet.Unicode)]
        static extern IntPtr GetModuleHandle(string module);
        [System.Runtime.InteropServices.DllImport("kernel32.dll",CharSet=System.Runtime.InteropServices.CharSet.Unicode)]
        static extern IntPtr LoadLibraryEx(string file,IntPtr reserved,uint flags);
        [System.Runtime.InteropServices.DllImport("kernel32.dll")]
        static extern bool FreeLibrary(IntPtr library);
        public static ACImage FromIconLibrary(int id,string library)
        {
            var module=GetModuleHandle(library);
            if(module==IntPtr.Zero&&!String.Equals(Path.GetFileName(library),Path.GetFileName(Service.PluginFile),StringComparison.OrdinalIgnoreCase))return new ACImage();
            return FromIconLibrary(id,module.ToInt32());
        }
        public static ACImage FromIconLibrary(int id, int library)
        {
            if(id<1 || id>65535)return new ACImage();
            var module=new IntPtr(library);
            // The bound assembly lives in memory. A plugin looking up its own
            // filename gets no module handle. Open its original PE as resource data.
            bool ownModule=library==0 || library==-1;
            if(ownModule && !String.IsNullOrEmpty(Service.PluginFile))
                module=LoadLibraryEx(Service.PluginFile,IntPtr.Zero,0x22);
            if(module==IntPtr.Zero || module==new IntPtr(-1))return new ACImage();
            try
            {
                var handle=LoadIconImage(module,new IntPtr(id),1,16,16,0);
                if(handle==IntPtr.Zero)return new ACImage();
                try { using(var bitmap=System.Drawing.Icon.FromHandle(handle).ToBitmap())return new ACImage(bitmap); }
                finally { DestroyIcon(handle); }
            }
            finally { if(ownModule)FreeLibrary(module); }
        }
        public static implicit operator ACImage(int id) { return new ACImage(id); }
    }

    public class ControlGroup : IDisposable
    {
        private readonly Dictionary<string,HudControl> names = new Dictionary<string,HudControl>(StringComparer.OrdinalIgnoreCase);
        private readonly Dictionary<HudControl,List<HudControl>> children = new Dictionary<HudControl,List<HudControl>>();
        private HudControl root;
        internal HudView View { get; set; }
        internal bool HasDataControls { get; private set; }
        internal Action<HudControl> Attached;
        public HudControl HeadControl { get { return root; } set { root = value; if (value != null) { Register(value, null); Attached?.Invoke(value); } } }
        public HudControl this[string name] { get { HudControl c; return name != null && names.TryGetValue(name,out c) ? c : null; } }
        public HudControl ParentOf(string name) { return this[name]?.Parent; }
        public ReadOnlyCollection<HudControl> ChildrenOf(HudControl parent)
        {
            List<HudControl> list;
            return (parent != null && children.TryGetValue(parent,out list) ? list : new List<HudControl>()).AsReadOnly();
        }
        internal void Register(HudControl c, HudControl parent)
        {
            if(c is HudList || c is HudCombo)HasDataControls=true;
            c.Group = this;
            c.Parent = parent;
            if(c is HudImageStack stack)stack.RegisterLayers(this);
            c.Theme.SavedValues=()=>View?.Theme.SavedValues?.Invoke();
            c.Theme.PaintFill=(target,name,bounds)=>View?.Theme.PaintFill?.Invoke(target,name,bounds);
            if (!String.IsNullOrEmpty(c.Name)) names[c.Name] = c;
            if (parent == null) return;
            if (!children.ContainsKey(parent)) children[parent] = new List<HudControl>();
            children[parent].Add(c);
        }
        internal void Remove(HudControl c)
        {
            if(c.Name!=null&&names.TryGetValue(c.Name,out var old)&&old==c)names.Remove(c.Name);
            if(c.Parent!=null&&children.TryGetValue(c.Parent,out var list)&&list.Remove(c))c.Parent.RemovedChild(c);
            children.Remove(c);
        }
        internal void MoveChild(HudControl parent,HudControl child,int index)
        {
            var ordered=children[parent];
            ordered.Remove(child);
            ordered.Insert(index,child);
        }
        public int Count { get { return names.Count; } }
        public void Dispose()
        {
            root?.Dispose();
            foreach(var control in names.Values.ToArray())control.Dispose();
            names.Clear();children.Clear();root=null;Attached=null;View=null;
        }
    }

    public class ViewProperties : IDisposable
    {
        internal Form Window;
        private string title;
        public string Title { get { return title; } set { title=value; if(Window!=null)Window.Text=value; Service.Refresh(); } }
        private int width,height;
        public int Width
        {
            get { return Window?.ClientSize.Width??width; }
            set { width=value;if(Window!=null&&Width!=value)Window.ClientSize=new Size(Math.Max(1,value),Height); }
        }
        public int Height
        {
            get { return Window?.ClientSize.Height??height; }
            set { height=value;if(Window!=null&&Height!=value)Window.ClientSize=new Size(Width,Math.Max(1,value)); }
        }
        ACImage icon;
        bool showInBar=true;
        public ACImage Icon { get { return icon; } set { icon=value; Service.Refresh(); } }
        public event EventHandler ShowInBarChanged;
        public bool ShowInBar { get { return showInBar; } set { if(showInBar==value)return; showInBar=value; ShowInBarChanged?.Invoke(this,EventArgs.Empty); Service.Refresh(); } }
        public void Dispose()
        {
            if (Window == null) return;
            var view=(HudView)this;
            foreach(var button in view.WindowButtons.ToArray())button.Dispose();
            view.Controls.Dispose();
            Window.Dispose();
            Window = null;
            ((HudView)this).Unregister();
            Service.Refresh();
        }
    }

    public class HudView : ViewProperties
    {
        static int nextToolbarId;
        public int ToolbarId { get; } = ++nextToolbarId;
        public HudViewDrawStyle Theme { get; }=new HudViewDrawStyle();
        public string WindowKey { get; private set; }
        private bool visible;
        public event EventHandler VisibleChanged;
        internal int Activation;
        static HudControl focused;
        static long nextOrder;
        long order;
        public static event EventHandler FocusChanged;
        public static HudControl FocusControl
        {
            get=>focused;
            set
            {
                if(focused==value)return;
                var previous=focused;
                focused=value;
                previous?.NotifyFocus(false);
                if(focused!=value)return;
                focused?.Group?.View?.BringForward();
                focused?.NotifyFocus(true);
                FocusChanged?.Invoke(null,null);
            }
        }
        internal void BringForward(){order=++nextOrder;}
        internal int DrawPriority=>unchecked(ForcedZOrder-(Ghosted?10:0));
        public bool IsTopView=>Visible && !Service.Views.Any(v=>v.Visible && (v.DrawPriority>DrawPriority ||
            (v.DrawPriority==DrawPriority && v.order>order)));
        public HudControl MainControl=>Controls.HeadControl;
        public ControlGroup Controls { get; private set; }
        public HudControl this[string name] { get { return Controls[name]; } }
        public bool Ghosted {get;set;}
        public bool ShowIcon {get;set;}=true;
        public Point Location { get { return Window.Location; } set { Window.Location = value; } }
        public bool ClickThrough {get;set;}
        private bool userClickThroughable=true;
        public bool UserClickThroughable
        {
            get{return userClickThroughable;}
            set{userClickThroughable=value;if(!value)ClickThrough=false;}
        }
        private int alpha=255;
        public int Alpha {get{return alpha;}set{alpha=Math.Max(40,Math.Min(255,value));}}
        internal readonly List<cUserWindowButton> WindowButtons=new List<cUserWindowButton>();
        public class cUserWindowButton : IDisposable
        {
            internal readonly HudView Owner;
            internal readonly HudImageButton Control=new HudImageButton();
            public ACImage UpImage {get{return Control.Image_Up;}set{Control.Image_Up=value;}}
            public ACImage DownImage {get{return Control.Image_Up_Pressing;}set{Control.Image_Up_Pressing=value;}}
            public int ZOrder {get;set;}
            public bool Visible {get{return Control.Visible;}set{Control.Visible=value;}}
            public bool Enabled {get{return Control.Widget.Enabled;}set{Control.Widget.Enabled=value;}}
            public string Tooltip {get{return Control.Tooltip;}set{Control.Tooltip=value;}}
            public event EventHandler Hit {add{Control.Hit+=value;}remove{Control.Hit-=value;}}
            internal cUserWindowButton(HudView owner){Owner=owner;Control.Group=owner.Controls;}
            public void Dispose(){Owner.WindowButtons.Remove(this);Control.Dispose();}
        }
        public cUserWindowButton CreateWindowButton(ACImage up,ACImage down,int zorder)
        {var button=new cUserWindowButton(this){UpImage=up,DownImage=down,ZOrder=zorder};WindowButtons.Add(button);return button;}
        public void RemoveWindowButton(cUserWindowButton button){button?.Dispose();}
        public Size TotalSize
        {
            get
            {
                string suffix=UserResizeable?"_Size_Resizeable":"_Size";
                return new Size(ClientArea.Width+Theme.GetVal<int>("ViewBorderLeft"+suffix)+Theme.GetVal<int>("ViewBorderRight"+suffix),
                    ClientArea.Height+Theme.GetVal<int>("ViewBorderTop"+suffix)+Theme.GetVal<int>("ViewBorderBottom"+suffix)+
                    Theme.GetVal<int>("ViewTitleBar_Size")+Theme.GetVal<int>("ViewTitleBottomBorder_Size"));
            }
        }
        public bool Visible
        {
            get { return visible; }
            set
            {
                bool changed=visible!=value;
                visible=value;
                if(value){++Activation;BringForward();}
                else if(FocusControl?.Group?.View==this)FocusControl=null;
                if(changed)VisibleChanged?.Invoke(this,null);
            }
        }
        public Size ClientArea { get { return Window.ClientSize; } set { Window.ClientSize = value; } }
        public Size MaximumClientArea { get { return Window.MaximumSize; } set { Window.MaximumSize = value; } }
        public Size MinimumClientArea { get { return Window.MinimumSize; } set { Window.MinimumSize = value; } }
        public static ReadOnlyCollection<HudView> GetAllViews() { return Service.Views.AsReadOnly(); }
        public static event EventHandler ViewCreated,ViewDestroyed;
        internal void Unregister(){if(Service.Views.Remove(this))ViewDestroyed?.Invoke(this,EventArgs.Empty);}
        public bool UserMinimizable { get {return Window.MinimizeBox;} set { Window.MinimizeBox = value; } }
        bool userGhostable=true;
        public bool UserGhostable
        {
            get=>userGhostable;
            set{userGhostable=value;if(!value)Ghosted=false;}
        }
        public bool UserAlphaChangeable { get; set; }=true;
        public int ForcedZOrder { get; set; }
        public bool UserResizeable { get; set; }
        public event EventHandler Moved;
        public event EventHandler Resize;
        public HudView(ViewProperties p, ControlGroup group) : this(p,group,p.Title) {}
        public HudView() : this(new ViewProperties(),new ControlGroup(),"") {}
        public HudView(string title,int width,int height,ACImage icon,bool showInBar,string windowKey)
            :this(new ViewProperties {Title=title,Width=width,Height=height,Icon=icon,ShowInBar=showInBar},new ControlGroup(),windowKey) {}
        public HudView(string title, int w, int h, ACImage icon) : this(new ViewProperties {Title=title,Width=w,Height=h,Icon=icon},new ControlGroup()) {}
        public HudView(ViewProperties p, ControlGroup group,string key)
        {
            Controls = group;
            Title = p.Title; Width = p.Width; Height = p.Height;
            WindowKey=key;
            Theme.SavedValues=()=>Service.ThemeValues?.Invoke(this);
            Theme.PaintFill=(target,name,bounds)=>Service.ThemeFill?.Invoke(this,target,name,bounds);
            ShowInBar = p.ShowInBar; Icon = p.Icon;
            Window = new Form { Text=Title, FormBorderStyle=FormBorderStyle.None, AutoScroll=false, ClientSize=new Size(Math.Max(Width,1),Math.Max(Height,1)), AutoScaleMode=AutoScaleMode.None };
            group.View=this;
            if(group.HeadControl != null) Attach(group.HeadControl);
            group.Attached=Attach;
            Window.FormClosing += (s,e) => { if(e.CloseReason == CloseReason.UserClosing){ e.Cancel=true; Visible=false; } };
            Window.Resize += (s,e) => Resize?.Invoke(this,EventArgs.Empty);
            Window.Move += (s,e) => Moved?.Invoke(this, e);
            LoadUserSettings();
            Service.Views.Add(this);
            ViewCreated?.Invoke(this,EventArgs.Empty);
            Service.Refresh();
        }
        internal void Attach(HudControl c)
        {
            Window.Controls.Clear();
            c.Widget.Dock = DockStyle.Fill;
            Window.Controls.Add(c.Widget);
        }
        // Import retail client dimensions. Placement belongs to the in-game desktop.
        public void LoadUserSettings()
        {
            if(Window!=null && UserResizeable && Service.SavedClientSize!=null)
            {
                var size=Service.SavedClientSize(this);
                if(!size.IsEmpty)ClientArea=size;
            }
            if(Window != null && !Screen.AllScreens.Any(s=>s.WorkingArea.IntersectsWith(Window.Bounds))) Window.Location = new Point(40,40);
        }
    }

    public static class TooltipSystem
    {
        public class cTooltipInfo { public string Text {get; internal set;} internal ToolTip Tip; internal HudControl Control; }
        public static cTooltipInfo AssociateTooltip(HudControl c,string text)
        {
            var info = new cTooltipInfo { Text=text,Tip=new ToolTip(),Control=c };
            c.Tooltip=text;
            info.Tip.SetToolTip(c.Widget,text);
            return info;
        }
        public static void RemoveTooltip(cTooltipInfo info) { if(info==null)return; if(info.Control?.Tooltip==info.Text && info.Control!=null)info.Control.Tooltip=null; info.Tip.Dispose(); }
    }
}

namespace VirindiViewService.HudBar
{
    public class sHudInfo
    {
        public string EntryName;
        public ACImage icon;
        public int group, zorder;
        public bool hudvisible;
    }
    public class cHudBarHud
    {
        // AC:Unreal stacks the shared plugin toolbar vertically.
        public bool Horizontal => false;
        public delegate void ClickedDelegate(int id);
        public event ClickedDelegate Clicked;
        private int next;
        public readonly Dictionary<int,sHudInfo> Items = new Dictionary<int,sHudInfo>();
        public int AddHud(sHudInfo info) { int id=++next; Items.Add(id,info); Service.Refresh(); return id; }
        public void RemoveHud(int id) { Items.Remove(id); Service.Refresh(); }
        public void SetHudEnabled(int id,bool value) { if(Items.ContainsKey(id))Items[id].hudvisible=value; }
        public void Click(int id) { if(Items.ContainsKey(id))Clicked?.Invoke(id); }
    }
}

namespace VirindiViewService.XMLParsers
{
    public class Decal3XMLParser
    {
        private int serial;
        public void ParseFromResource(string name, out ViewProperties props, out ControlGroup controls)
        {
            using(var stream=Service.Plugin.GetManifestResourceStream(name))
            {
                if(stream==null)throw new InvalidDataException("Missing plugin view "+name);
                using(var reader=new StreamReader(stream)) Parse(reader.ReadToEnd(),out props,out controls);
            }
        }
        public void Parse(string xml, out ViewProperties props, out ControlGroup controls)
        {
            XElement root;
            using(var reader=XmlReader.Create(new StringReader(xml.TrimStart('\uFEFF')),
                new XmlReaderSettings { DtdProcessing=DtdProcessing.Prohibit, XmlResolver=null, MaxCharactersInDocument=2000000 }))
                root=XElement.Load(reader);
            // Decal 3 XML dimensions include the OldDecal title bar. HudView.ClientArea excludes it.
            const int oldDecalTitleHeight=24;
            props=new ViewProperties { Title=(string)root.Attribute("title")??"Plugin", Width=Num(root,"width",360),
                Height=Math.Max(1,Num(root,"height",260)-oldDecalTitleHeight) };
            int icon;
            if(int.TryParse((string)root.Attribute("icon"),out icon) && icon>0)props.Icon=new ACImage(icon);
            controls=new ControlGroup();
            // Decal3XMLParser attaches the first control as the view root.
            var head=root.Element("control");
            controls.HeadControl=head==null?new HudFixedLayout():Read(head,controls,null);
        }
        static int Num(XElement node,string key,int fallback=0)
        {
            int n;
            return Int32.TryParse((string)node.Attribute(key),out n)?Math.Max(-8192,Math.Min(8192,n)):fallback;
        }
        static void ReadAppearance(XElement node,HudControl control)
        {
            // Decal XML uses Windows COLORREF (low byte red). VVS converts
            // the classic font-size field to points with a factor of 0.611.
            if(int.TryParse((string)node.Attribute("textcolor"),out int ink))
                control.SetInk(ColorTranslator.FromWin32(ink));
            if(int.TryParse((string)node.Attribute("facecolor"),out int face))
                control.SetFace(ColorTranslator.FromWin32(face));
            control.FaceName=(string)node.Attribute("fontface");
            if(int.TryParse((string)node.Attribute("fontsize"),out int size))
                control.PointSize=Math.Max(1,Math.Min(96,(int)(size*0.611f)));
            var style=(string)node.Attribute("fontstyle")??"";
            control.Bold=style.IndexOf("bold",StringComparison.OrdinalIgnoreCase)>=0;
            control.Italic=style.IndexOf("italic",StringComparison.OrdinalIgnoreCase)>=0;
            string alignment=((string)node.Attribute("justify")??(string)node.Attribute("align")??"").Trim().ToLowerInvariant();
            control.Alignment=alignment=="center"?1:alignment=="right"?2:0;
            control.RowHeight=Num(node,"rowheight",0);
            if(int.TryParse((string)node.Attribute("imageportalsrc"),out int image)&&image>0)
                control.BackgroundImageId=image;
        }
        static string Kind(XElement e) { return ((string)e.Attribute("progid")??"").Split('.').Last().ToLowerInvariant(); }
        HudControl Read(XElement node,ControlGroup group,HudControl parent)
        {
            string text=(string)node.Attribute("text")??"";
            HudControl c;
            switch(Kind(node))
            {
                case "notebook": c=new HudTabView();break;
                case "checkbox": c=new HudCheckBox {Text=text,Checked=Num(node,"checked")!=0};break;
                case "statictext": c=new HudStaticText {Text=text};break;
                case "pushbutton": c=new HudButton {Text=text};break;
                case "button": c=new HudImageButton();break;
                case "edit": c=new HudTextBox {Text=text};break;
                case "choice":
                    var combo=new HudCombo(group);
                    foreach(var opt in node.Elements("option"))combo.AddItem((string)opt.Attribute("text")??(string)opt.Attribute("label")??opt.Value,null);
                    combo.Current=Num(node,"selected",0);
                    c=combo;break;
                case "list":
                    var list=new HudList();
                    var columns=node.Elements("column").ToArray();
                    int remaining=Num(node,"width")-16-2*list.WPaddingOuter-Math.Max(0,columns.Length-1)*list.WPadding;
                    var widths=new int[columns.Length];
                    int flexible=0;
                    for(int i=0;i<columns.Length;i++)
                    {
                        var kind=Kind(columns[i]);
                        widths[i]=kind=="checkcolumn"?13:Num(columns[i],"fixedwidth",kind=="iconcolumn"?16:0);
                        if(widths[i]<=0)flexible++;
                        else remaining-=widths[i];
                    }
                    for(int i=0;i<columns.Length;i++)
                    {
                        var col=columns[i];
                        var kind=Kind(col);
                        list.AddColumn(kind=="checkcolumn"?typeof(HudCheckBox):kind=="iconcolumn"?typeof(HudPictureBox):typeof(HudStaticText),
                            widths[i]>0?widths[i]:Math.Max(0,remaining/flexible),(string)col.Attribute("name")??"");
                    }
                    c=list;break;
                case "slider": c=new HudHSlider {Min=Num(node,"minimum",Num(node,"min")),Max=Num(node,"maximum",Num(node,"max",100))};break;
                case "progress":
                    var progress=new HudProgressBar();
                    progress.Suffix=(string)node.Attribute("posttext")??"";
                    progress.PreText=(string)node.Attribute("pretext")??"";
                    progress.Max=Num(node,"maxvalue",100);
                    progress.Position=Num(node,"value");
                    progress.DrawText=Num(node,"drawtext",1)!=0;
                    progress.BorderWidth=Num(node,"border");
                    if(int.TryParse((string)node.Attribute("bordercolor"),out int edge))progress.BorderColor=ColorTranslator.FromWin32(edge);
                    if(int.TryParse((string)node.Attribute("fillcolor"),out int fill))progress.Filled=ColorTranslator.FromWin32(fill);
                    c=progress;break;
                case "imagestack": c=new HudImageStack();break;
                case "fixedlayout": c=new HudFixedLayout();break;
                default: throw new NotSupportedException("Unknown view control "+Kind(node));
            }
            ReadAppearance(node,c);
            c.Name=(string)node.Attribute("name")??"";
            c.XMLID=Num(node,"id",++serial);
            c.Widget.Name=c.Name;
            c.Widget.Bounds=new Rectangle(Num(node,"left"),Num(node,"top"),Num(node,"width",100),Num(node,"height",22));
            if(c is HudTabView && node.Attribute("width")==null)c.Widget.Dock=DockStyle.Fill;
            group.Register(c,parent);
            if(parent is HudFixedLayout)parent.Widget.Controls.Add(c.Widget);
            foreach(var child in node.Elements("control"))Read(child,group,c);
            foreach(var page in node.Elements("page"))
            {
                var content=page.Element("control");
                if(content!=null)((HudTabView)c).Add((string)page.Attribute("label")??"",Read(content,group,c));
            }
            return c;
        }
    }
}

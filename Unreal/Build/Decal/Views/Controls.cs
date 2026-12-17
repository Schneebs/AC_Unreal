using System;
using System.Collections.Generic;
using System.Linq;
using System.Drawing;
using System.Windows.Forms;

namespace VirindiViewService.Controls
{
    public class ControlMouseEventArgs : EventArgs
    {
        public enum MouseEventType { MouseDown,MouseUp,MouseMove,MouseWheel,MouseHit }
        public MouseEventType EventType { get; internal set; }
        public enum MouseButton {Left,Right,None}
        public int X {get;internal set;}
        public int Y {get;internal set;}
        public int InitialX {get;internal set;}
        public int InitialY {get;internal set;}
        public int WheelAmount {get;internal set;}
        public MouseButton Button {get;internal set;}
    }

    public class ControlKeyEventArgs : EventArgs
    {
        public enum KeyEventType {KeyDown,KeyUp,KeyPress}
        public KeyEventType EventType {get;internal set;}
        public bool Eat {get;set;}
        public char Char {get;internal set;}
        public byte ScanCode {get;internal set;}
        public bool IsExtendedKey {get;internal set;}
        public ushort RepeatCount {get;internal set;}
    }
    public partial class HudControl : IDisposable
    {
        static int nextViewControl;
        internal readonly int ViewControlId=++nextViewControl;
        internal string Tooltip;
        // Preserve authored overrides independently of inherited WinForms system colors.
        internal Color? Ink, FaceColor;
        internal string FaceName;
        internal int PointSize, Alignment, RowHeight;
        internal bool Bold, Italic;
        internal int BackgroundImageId;
        internal void SetInk(Color? value)
        {
            Ink=value;
            Widget.ForeColor=value??Color.Empty;
            Updated?.Invoke();
        }
        internal void SetFace(Color value)
        {
            FaceColor=value;
            if(value.A==255)Widget.BackColor=value;
        }
        internal Control Widget;
        internal HudControl Parent;
        bool itemOwned;
        internal void AttachAsItem()
        {
            if(itemOwned||Parent!=null||Widget.IsDisposed)throw new ArgumentException("The control is already in use.");
            itemOwned=true;
        }
        internal Action Updated;
        internal bool Dirty=true;
        bool onScreen;
        bool drawStatePending;
        Rectangle displayedBounds;
        public bool OnScreenNow {get{return onScreen;}}
        public bool ViewVisible {get{return Group?.View?.Visible??true;}}
        public event EventHandler DrawStateChange,GotFocus;
        public string InternalName {get{return Name;}set{Name=value;Widget.Name=value;}}
        internal void Displayed(bool value)
        {var bounds=ClipRegion;if(value==onScreen&&(!value||bounds==displayedBounds))return;onScreen=value;displayedBounds=bounds;drawStatePending=true;}
        internal void NotifyDrawState(){if(!drawStatePending)return;drawStatePending=false;DrawStateChange?.Invoke(this,EventArgs.Empty);}
        public string Name {get; internal set;}
        public int XMLID {get; internal set;}
        public ControlGroup Group {get; internal set;}
        // Hidden WinForms tab pages can retain their default size. VVS plugins use
        // these bounds during initialization and resize, before the first paint.
        internal Rectangle BoundsWithin(Rectangle parentBounds)
        {
            if(Parent is HudTabView tabs)return tabs.PageBounds(parentBounds);
            if(Widget.Dock==DockStyle.Fill)return parentBounds;
            var bounds=Widget.Bounds;
            bounds.Offset(parentBounds.Location);
            return bounds;
        }
        public Rectangle ClipRegion
        {
            get
            {
                if(Parent!=null)return BoundsWithin(Parent.ClipRegion);
                var view=Group?.View;
                return view?.Window!=null && this==Group.HeadControl ? new Rectangle(Point.Empty,view.ClientArea) : Widget.Bounds;
            }
        }
        public Rectangle SavedClipRegion { get { return ClipRegion; } }
        public Rectangle SavedViewRect { get { var form=Widget.FindForm(); return form==null?Widget.Bounds:form.RectangleToClient(Widget.RectangleToScreen(Widget.ClientRectangle)); } }
        public bool HasFocus {get {return HudView.FocusControl==this;}}
        private bool visible=true;
        public virtual bool Visible {get {return visible;} set {visible=value;Widget.Visible=value;}}
        public event EventHandler<ControlKeyEventArgs> KeyEvent;
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern uint MapVirtualKeyW(uint code,uint mapType);
        internal bool NotifyKey(bool down,int key)
        {
            const uint virtualKeyToExtendedScanCode=4;
            uint scan=MapVirtualKeyW((uint)key,virtualKeyToExtendedScanCode);
            var e=new ControlKeyEventArgs {EventType=down?ControlKeyEventArgs.KeyEventType.KeyDown:ControlKeyEventArgs.KeyEventType.KeyUp,
                ScanCode=(byte)scan,IsExtendedKey=(scan>>8)==0xe0,RepeatCount=1};
            KeyEvent?.Invoke(this,e);return e.Eat;
        }
        public event EventHandler Hit,LostFocus;
        internal bool HasClickHandler {get{return Hit!=null||MouseEvent!=null;}}
        public event EventHandler ThemeChanged;
        public HudViewDrawStyle Theme {get;}=new HudViewDrawStyle();
        public event EventHandler<ControlMouseEventArgs> MouseEvent;
        internal readonly bool CustomDraw;
        public HudControl():this(new Panel()){CustomDraw=true;}
        public virtual bool CanDraw {get;set;}=true;
        public event EventHandler DrawBegun;
        public virtual void DrawNow(DxTexture target){DrawBegun?.Invoke(this,null);}
        protected HudControl(Control widget)
        {
            Widget=widget;
            Widget.SystemColorsChanged+=(s,e)=>ThemeChanged?.Invoke(this,e);
            Widget.Click+=(s,e)=>{ Hit?.Invoke(this,e); Mouse(ControlMouseEventArgs.MouseEventType.MouseHit); };
            Widget.MouseDown+=(s,e)=>Mouse(ControlMouseEventArgs.MouseEventType.MouseDown);
            Widget.MouseUp+=(s,e)=>Mouse(ControlMouseEventArgs.MouseEventType.MouseUp);
            Widget.GotFocus+=(s,e)=>Focus(true);
            Widget.LostFocus+=(s,e)=>Focus(false);
        }
        internal virtual void Activate()
        {
            Mouse(ControlMouseEventArgs.MouseEventType.MouseDown);
            Mouse(ControlMouseEventArgs.MouseEventType.MouseUp);
            Hit?.Invoke(this,EventArgs.Empty);
            Mouse(ControlMouseEventArgs.MouseEventType.MouseHit);
        }
        private void Mouse(ControlMouseEventArgs.MouseEventType kind) {MouseEvent?.Invoke(this,new ControlMouseEventArgs {EventType=kind});}
        internal void Focus(bool value)
        {
            if(value)HudView.FocusControl=this;
            else if(HudView.FocusControl==this)HudView.FocusControl=null;
        }
        internal void NotifyFocus(bool value)=>(value?GotFocus:LostFocus)?.Invoke(this,EventArgs.Empty);
        public virtual void RemovedChild(HudControl child){}
        public virtual void MouseMove(Point point){Pointer(ControlMouseEventArgs.MouseEventType.MouseMove,point,point,ControlMouseEventArgs.MouseButton.None,0);}
        public virtual void MouseDown(Point point){Pointer(ControlMouseEventArgs.MouseEventType.MouseDown,point,point,ControlMouseEventArgs.MouseButton.Left,0);}
        public virtual void MouseUp(Point point,Point initial){Pointer(ControlMouseEventArgs.MouseEventType.MouseUp,point,initial,ControlMouseEventArgs.MouseButton.Left,0);if(ClipRegion.Contains(point))Pointer(ControlMouseEventArgs.MouseEventType.MouseHit,point,initial,ControlMouseEventArgs.MouseButton.Left,0);}
        internal void Pointer(ControlMouseEventArgs.MouseEventType type,Point point,Point initial,ControlMouseEventArgs.MouseButton button,int wheel)
        {
            if(type==ControlMouseEventArgs.MouseEventType.MouseDown)Focus(true);
            MouseEvent?.Invoke(this,new ControlMouseEventArgs {EventType=type,X=point.X,Y=point.Y,InitialX=initial.X,InitialY=initial.Y,Button=button,WheelAmount=wheel});
            if(type==ControlMouseEventArgs.MouseEventType.MouseHit)Hit?.Invoke(this,EventArgs.Empty);
        }
        public void Invalidate(){Dirty=true;Widget.Invalidate(); Updated?.Invoke();}
        public virtual void Dispose(){if(Widget.IsDisposed)return;target?.Dispose();foreach(var child in Group?.ChildrenOf(this).ToArray()??new HudControl[0])child.Dispose();Focus(false);Displayed(false);NotifyDrawState();Group?.Remove(this);Widget.Dispose();}
        internal virtual string Caption {get{return Widget.Text;}}
    }

    public class HudPictureBox : HudControl
    {
        public HudPictureBox():base(new PictureBox {SizeMode=PictureBoxSizeMode.Zoom}){}
        protected HudPictureBox(Control w):base(w){}
        private ACImage image;
        public ACImage Image {get{return image;}set{image=value;if(Widget is PictureBox p)p.Image=value?.Bitmap;Updated?.Invoke();}}
        internal override string Caption {get{return image==null?"":image.PortalImageID.ToString();}}
    }
    public class HudButton : HudPictureBox
    {
        ACImage overlay;
        Rectangle overlayRegion;
        public ACImage OverlayImage {get{return overlay;}set{overlay=value;Invalidate();}}
        public Rectangle OverlayImageRectangle {get{return overlayRegion;}set{overlayRegion=value;Invalidate();}}
        public HudButton():base(new Button {Padding=Padding.Empty,FlatStyle=FlatStyle.Popup}){}
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
    }
    public class HudImageButton : HudControl
    {
        public HudImageButton():base(new Button {FlatStyle=FlatStyle.Popup}){}
        private ACImage up,background;
        public ACImage Image_Up {internal get{return up;}set{up=value;((Button)Widget).Image=value?.Bitmap;}}
        public ACImage Image_Background {internal get{return background;}set{background=value;Widget.BackgroundImage=value?.Bitmap;}}
        public ACImage Image_Background2 {get;set;}
        public ACImage Image_Up_Pressing {get;set;}
    }
    public class HudThemeElement : HudControl
    {
        public HudThemeElement():base(new Panel()){}
        public string FillElement {get;set;}
    }
    public class HudStaticText : HudControl
    {
        public HudStaticText():base(new Label {AutoEllipsis=true}){}
        public string Text {get{return Widget.Text;}set{Widget.Text=value;Updated?.Invoke();}}
        public Color TextColor {get{return Ink??Color.White;}set{SetInk(value);}}
        public int FontHeight {get{return PointSize>0?PointSize:8;}set{PointSize=Math.Max(1,Math.Min(96,value));}}
        public string FontName {get{return FaceName??"Times New Roman";}set{FaceName=value;}}
        public void SetDefaultFontHeight(){PointSize=0;}
        public void SetDefaultFontName(){FaceName=null;}
        public WriteTextFormats TextAlignment {get{return (WriteTextFormats)Alignment;}set{Alignment=(int)value;}}
        public void ResetTextColor(){SetInk(null);}
    }
    public class HudTextBox : HudPictureBox
    {
        public event EventHandler Change;
        internal event Action<bool> Committed;
        internal void Input(string text,bool enter){if(Text!=text){Text=text;Change?.Invoke(this,EventArgs.Empty);}if(enter)Committed?.Invoke(true);}
        public HudTextBox():base(new TextBox {AutoSize=false})
        { ((TextBox)Widget).TextChanged+=(s,e)=>{if(Widget.Focused)Change?.Invoke(this,e);}; }
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
    }
    public class HudProgressBar : LinearPositionControl
    {
        string prefix="";
        internal string Suffix="";
        internal Color? Filled,BorderColor;
        internal bool DrawText=true;
        internal int BorderWidth;
        internal ACImage EmptyArt,FilledArt;
        public ACImage ProgressEmpty {set{EmptyArt=value;Updated?.Invoke();}}
        public ACImage ProgressFilled {set{FilledArt=value;Updated?.Invoke();}}
        public Color TextColor {get{return Ink??Color.White;}set{SetInk(value);}}
        public HudProgressBar():base(new Label()){Changed+=(min,max,pos)=>RefreshText();RefreshText();}
        public string PreText {get{return prefix;}set{prefix=value;RefreshText();}}
        void RefreshText(){Widget.Text=prefix+Position+" / "+Max+Suffix;}
    }
    public class HudCheckBox : HudControl
    {
        public event EventHandler Change;
        public bool UserChangeable {get{return ((CheckBox)Widget).AutoCheck;}set{((CheckBox)Widget).AutoCheck=value;}}
        internal override void Activate(){if(UserChangeable)Checked=!Checked;base.Activate();if(UserChangeable)Change?.Invoke(this,EventArgs.Empty);}
        public HudCheckBox():base(new CheckBox()) {Widget.Click+=(s,e)=>{if(UserChangeable)Change?.Invoke(this,e);};}
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
        public bool Checked {get{return ((CheckBox)Widget).Checked;}set{((CheckBox)Widget).Checked=value;Updated?.Invoke();}}
        internal override string Caption {get{return Checked?"[x]":"[ ]";}}
    }
    public class HudFixedLayout : HudPictureBox
    {
        public HudFixedLayout():base(new Panel {AutoScroll=true}){}
        public void AddControl(HudControl c,Rectangle rect)
        {
            Group?.Register(c,this);
            c.Widget.Bounds=rect;
            Widget.Controls.Add(c.Widget);
        }
        public Rectangle GetControlRect(HudControl c){return c?.Widget.Bounds??Rectangle.Empty;}
        public Rectangle GetControlRect(string name){return GetControlRect(Group[name]);}
        public void SetControlRect(HudControl c,Rectangle rect){if(c!=null)c.Widget.Bounds=rect;}
        public void SetControlRect(string name,Rectangle rect){SetControlRect(Group[name],rect);}
    }
    public class HudImageStack : HudFixedLayout
    {
        readonly List<HudControl> layers=new List<HudControl>();
        // Status HUD rebuilds its stack to change a single value. Keep one generation
        // of private text surfaces so unchanged labels retain their rendered pixels.
        readonly Dictionary<int,HudDrawText> previousText=new Dictionary<int,HudDrawText>();
        internal void RegisterLayers(ControlGroup group)
        {foreach(var layer in layers)if(layer.Group!=group)group.Register(layer,this);}
        void AddLayer(Rectangle region,HudControl layer){layers.Add(layer);AddControl(layer,region);Invalidate();}
        void Replace(int index,HudControl layer)
        {
            var old=layers[index];
            var region=old.Widget.Bounds;
            old.Dispose();
            layers[index]=layer;
            AddControl(layer,region);
            Group?.MoveChild(this,layer,index);
            Invalidate();
        }
        public void Add(Rectangle region){Add(region,(ACImage)null);}
        public void Add(Rectangle region,ACImage image){AddLayer(region,new HudPictureBox {Image=image});}
        public void SetValue(int index,ACImage image)
        {if(layers[index] is HudPictureBox picture){picture.Image=image;Invalidate();}else Replace(index,new HudPictureBox {Image=image});}
        public void SetValue(int index,string text,Color color,Color shadow,string face,int size,int shadowSize,int shadowAlpha,WriteTextFormats flags)
        {
            if(layers[index] is HudDrawText label)label.SetText(text,color,shadow,face,size,shadowSize,shadowAlpha,flags);
            else Replace(index,new HudDrawText(text,color,shadow,face,size,shadowSize,shadowAlpha,flags));
        }
        public void Add(Rectangle region,string text,Color color,Color shadow,string face,int size,int shadowSize,int shadowAlpha,WriteTextFormats flags)
        {
            if(previousText.TryGetValue(layers.Count,out var label)){
                previousText.Remove(layers.Count);
                if(!label.Widget.IsDisposed){
                    label.SetText(text,color,shadow,face,size,shadowSize,shadowAlpha,flags);
                    AddLayer(region,label);
                    return;
                }
            }
            AddLayer(region,new HudDrawText(text,color,shadow,face,size,shadowSize,shadowAlpha,flags));
        }
        void DisposePreviousText()
        {
            foreach(var label in previousText.Values)label.Dispose();
            previousText.Clear();
        }
        public void Clear()
        {
            DisposePreviousText();
            long pixelsLeft=256*1024;
            for(int index=0;index<layers.Count;++index){
                var layer=layers[index];
                long pixels=(long)layer.Widget.Width*layer.Widget.Height;
                if(layer is HudDrawText label && pixels<=pixelsLeft && previousText.Count<128 && !layer.Widget.IsDisposed){
                    pixelsLeft-=pixels;
                    label.Displayed(false);
                    label.NotifyDrawState();
                    label.Group?.Remove(label);
                    label.Group=null;
                    label.Parent=null;
                    Widget.Controls.Remove(label.Widget);
                    previousText.Add(index,label);
                }else layer.Dispose();
            }
            layers.Clear();
            Invalidate();
        }
        public override void Dispose(){DisposePreviousText();base.Dispose();}
    }
    public class HudTabView : HudPictureBox
    {
        private readonly List<HudControl> pages=new List<HudControl>();
        private TabControl Tabs {get{return (TabControl)Widget;}}
        public event EventHandler OpenTabChange;
        public HudTabView():base(new TabControl {Multiline=false})
        {Tabs.SelectedIndexChanged+=(s,e)=>OpenTabChange?.Invoke(this,e);}
        internal int HeaderHeight {get{return Math.Max(1,Math.Min(128,Group?.View?.Theme.GetVal<int>("TabHeight")??16));}}
        internal Rectangle PageBounds(Rectangle bounds)
        {
            int header=HeaderHeight;
            return new Rectangle(bounds.X,bounds.Y+header,bounds.Width,Math.Max(0,bounds.Height-header));
        }
        public int CurrentTab {get{return Math.Max(Tabs.SelectedIndex,0);}set{if(value>=0&&value<pages.Count){var handle=Tabs.Handle;Tabs.SelectedIndex=value;}}}
        public HudControl this[int index] {get{return pages[index];}}
        internal void Add(string label,HudControl c)
        {
            pages.Add(c);
            var page=new TabPage(label);
            c.Widget.Dock=DockStyle.Fill;
            page.Controls.Add(c.Widget);
            Tabs.TabPages.Add(page);
        }
        public string GetTabName(int index){return Tabs.TabPages[index].Text;}
        public int TabCount {get{return pages.Count;}}
        public void AddTab(HudControl control,string label){Group?.Register(control,this);Add(label,control);}
    }
    public class HudCombo : HudControl
    {
        private readonly List<KeyValuePair<HudControl,object>> items=new List<KeyValuePair<HudControl,object>>();
        private ComboBox Box {get{return (ComboBox)Widget;}}
        public event EventHandler Change;
        internal void Choose(int index){if(index>=0 && index<Count){Current=index;Change?.Invoke(this,EventArgs.Empty);}}
        public HudCombo(ControlGroup group):base(new ComboBox {DropDownStyle=ComboBoxStyle.DropDownList})
        { Group=group;Box.SelectionChangeCommitted+=(s,e)=>Change?.Invoke(this,e); }
        public int Current {get{return Box.SelectedIndex;}set{if(value>=-1&&value<Count)Box.SelectedIndex=value;}}
        public int Count {get{return items.Count;}}
        public HudControl this[int index] {get{return items[index].Key;}}
        public void AddItem(string text,object data){InsertItem(Count,text,data);}
        public void AddItem(HudControl control,object data){InsertItem(Count,control,data);}
        public void InsertItem(int pos,string text,object data)
        {InsertItem(pos,new HudStaticText {Text=text},data);}
        public void InsertItem(int pos,HudControl item,object data)
        {
            if(item==null)throw new ArgumentNullException(nameof(item));
            if(pos<0||pos>Count)throw new ArgumentOutOfRangeException(nameof(pos));
            item.AttachAsItem();
            items.Insert(pos,new KeyValuePair<HudControl,object>(item,data));
            Box.Items.Insert(pos,item.Caption??"");
            if(Count==1)Box.SelectedIndex=0;
            item.Updated=()=>{int i=items.FindIndex(pair=>pair.Key==item);if(i>=0)Box.Items[i]=item.Caption??"";};
        }
        public void DeleteItem(int index){items[index].Key.Updated=null;items[index].Key.Dispose();items.RemoveAt(index);Box.Items.RemoveAt(index);}
        public void Clear(){foreach(var item in items){item.Key.Updated=null;item.Key.Dispose();}items.Clear();Box.Items.Clear();}
        public override void Dispose(){if(!Widget.IsDisposed)Clear();base.Dispose();}
    }
    public class LinearPositionControl : HudControl
    {
        public delegate void delScrollChanged(int min,int max,int position);
        public event delScrollChanged Changed;
        private TrackBar Bar {get{return (TrackBar)Widget;}}
        protected LinearPositionControl(Control widget):base(widget){}
        protected LinearPositionControl():this(new TrackBar {AutoSize=false,TickStyle=TickStyle.None})
        {Bar.Scroll+=(s,e)=>Changed?.Invoke(Min,Max,Position);}
        internal void Slide(int value){Position=value;Changed?.Invoke(Min,Max,Position);}
        int minimum,maximum=100,position;
        public int Min {get{return Widget is TrackBar?Bar.Minimum:minimum;}set{if(Widget is TrackBar)Bar.Minimum=value;else{minimum=value;Position=position;}}}
        public int Max {get{return Widget is TrackBar?Bar.Maximum:maximum;}set{if(Widget is TrackBar)Bar.Maximum=value;else{maximum=value;Position=position;}}}
        public int Position
        {
            get{return Widget is TrackBar?Bar.Value:position;}
            set{int clamped=Math.Max(Min,Math.Min(Max,value));if(Widget is TrackBar)Bar.Value=clamped;else{position=clamped;Changed?.Invoke(Min,Max,position);}}
        }
    }
    public class HudVScrollBar : LinearPositionControl {}
    public class HudHSlider : LinearPositionControl {}
    public class HudList : HudControl
    {
        public delegate void delClickedControl(object sender,int row,int column);
        public event delClickedControl Click;
        public class HudListRowAccessor
        {
            internal HudControl[] Cells;
            internal ListViewItem ListItem;
            public HudControl this[int index]
            {
                get{return Cells[index];}
                set
                {
                    if(value==null)throw new ArgumentNullException(nameof(value));
                    var old=Cells[index];
                    if(old==value)return;
                    value.AttachAsItem();
                    if(old!=null){old.Updated=null;old.Dispose();}
                    Cells[index]=value;
                    var sub=ListItem.SubItems[index];
                    value.Updated=()=>{sub.Text=value.Caption;sub.ForeColor=value.Widget.ForeColor;};
                    value.Updated();
                }
            }
        }
        private readonly List<Type> columns=new List<Type>();
        private readonly List<HudListRowAccessor> rows=new List<HudListRowAccessor>();
        private ListView List {get{return (ListView)Widget;}}
        public HudList(ControlGroup group):this(){Group=group;}
        public int WPaddingOuter {get;set;}=3;
        public int WPadding {get;set;}=7;
        int padding=2,controlHeight=16;
        public int Padding {get{return padding;}set{padding=Math.Max(0,value);RowHeight=controlHeight+padding;}}
        public int ControlHeight {get{return controlHeight;}set{controlHeight=Math.Max(1,value);RowHeight=controlHeight+padding;}}
        public int ScrollBarWidth {get{return SystemInformation.VerticalScrollBarWidth;}}
        public HudList():base(new ListView {View=View.Details,FullRowSelect=true,HeaderStyle=ColumnHeaderStyle.None,MultiSelect=false,HideSelection=false})
        {
            List.MouseClick+=(s,e)=>{
                var hit=List.HitTest(e.Location);
                if(hit.Item==null||hit.SubItem==null)return;
                int row=hit.Item.Index,col=hit.Item.SubItems.IndexOf(hit.SubItem);
                if(row<0||col<0)return;
                Choose(row,col);
            };
        }
        internal void Choose(int row,int col)
        {
            if(row<0||row>=RowCount||col<0||col>=ColumnCount)return;
            List.Items[row].Selected=true;
            if(rows[row][col] is HudCheckBox check)check.Activate();
            Click?.Invoke(this,row,col);
        }
        public int ColumnCount {get{return columns.Count;}}
        internal bool IsTextColumn(int column){return typeof(HudStaticText).IsAssignableFrom(columns[column]);}
        public int RowCount {get{return rows.Count;}}
        public void SetColumnWidth(int column,int width){List.Columns[column].Width=Math.Max(0,width);}
        public int ScrollPosition
        {
            get{return List.TopItem?.Index??0;}
            set{if(value>=0&&value<RowCount)List.TopItem=List.Items[value];}
        }
        public HudListRowAccessor this[int row] {get{return rows[row];}}
        public void AddColumn(Type type,int width,string name)
        {
            columns.Add(type);
            List.Columns.Add(name,Math.Max(0,width));
        }
        public HudListRowAccessor AddRow(){return InsertRow(RowCount);}
        public HudListRowAccessor InsertRow(int row)
        {
            var entry=new HudListRowAccessor {Cells=new HudControl[ColumnCount]};
            var item=entry.ListItem=new ListViewItem {UseItemStyleForSubItems=false};
            for(int i=0;i<ColumnCount;i++)
            {
                Type t=columns[i];
                if(i>0)item.SubItems.Add("");
                entry[i]=(HudControl)Activator.CreateInstance(t);
            }
            rows.Insert(row,entry);List.Items.Insert(row,item);
            return entry;
        }
        public void RemoveRow(int index){foreach(var cell in rows[index].Cells)cell.Dispose();List.Items.RemoveAt(index);rows.RemoveAt(index);}
        public void ClearRows(){List.Items.Clear();foreach(var row in rows)foreach(var cell in row.Cells)cell.Dispose();rows.Clear();}
        public void ClearColumnsAndRows(){ClearRows();columns.Clear();List.Columns.Clear();}
        public override void Dispose(){if(!Widget.IsDisposed)ClearRows();base.Dispose();}
    }
    // The optional Awesomium browser backend is absent in the in-game renderer.
    // Retail plugins query IsAvailable before showing their embedded-browser UI.
    public class HudBrowser : HudControl
    {
        public static bool IsAvailable {get{return false;}}
        public delegate void delTC();
        public event delTC TitleChanged {add{} remove{}}
        public HudBrowser(int width,int height):base(new Panel {Size=new Size(width,height)}){}
        public void Navigate(string url){}
    }
    public class HudConsole : HudControl
    {
        public enum eACTextColor { Default=0,Green0=0,Green1=1,White2=2,Yellow3=3,DkYellow4=4,Purple5=5,Red6=6,Blue7=7,LtRed8=8,LtRed9=9,Yellow10=10,DkYellow11=11,Gray12=12,Teal13=13,LtBlue14=14,Red15=15,Green16=16,Blue17=17,Orange18=18,Yellow19=19,Green20=20,Red21=21,LtRed22=22,Green23=23,Green24=24,Green25=25,ErrorRed26=26,LtBlue27=27,LtBlue28=28,LtBlue29=29,LinkGreen=99 }
        public HudConsole():base(new RichTextBox {ReadOnly=true,DetectUrls=true,BorderStyle=BorderStyle.None}){}
        public delegate void delString(HudConsole sender,string value);
        public static event delString LinkClicked;
        public void ActivateLink(string value){LinkClicked?.Invoke(this,value);}
        static readonly System.Text.RegularExpressions.Regex Tell=new System.Text.RegularExpressions.Regex(
            @"<Tell:IIDString:[0-9]*:([^>]*)>([^<]*)<\\Tell>");
        internal sealed class ConsoleLine
        {
            internal string Text,Markup;
            internal int Color;
            internal readonly List<string> Targets=new List<string>();
        }
        internal readonly List<ConsoleLine> Lines=new List<ConsoleLine>();
        internal void ClickLink(string target)
        {if(Lines.Any(line=>line.Targets.Contains(target)))ActivateLink(target);}
        public void WriteLineTellParsed(string text,eConsoleColorClass kind)
        {
            text=text??"";
            if(text.Length>4096)text=text.Substring(0,4096);
            var line=new ConsoleLine{Text=text,Color=HudChatbox.ColorFor(kind)};
            if(text.Contains("<Tell:IIDString:"))
            {
                var markup=new System.Text.StringBuilder();
                int at=0;
                foreach(System.Text.RegularExpressions.Match link in Tell.Matches(text))
                {
                    string target=link.Groups[1].Value;
                    markup.Append(System.Security.SecurityElement.Escape(text.Substring(at,link.Index-at)))
                        .Append("<a id=\"vvs\" href=\"").Append(Convert.ToBase64String(System.Text.Encoding.UTF8.GetBytes(target)))
                        .Append("\">").Append(System.Security.SecurityElement.Escape(link.Groups[2].Value)).Append("</>");
                    line.Targets.Add(target);at=link.Index+link.Length;
                }
                if(at!=0)line.Markup=markup.Append(System.Security.SecurityElement.Escape(text.Substring(at))).ToString();
            }
            Lines.Add(line);
            if(Lines.Count>500)Lines.RemoveAt(0);
            Invalidate();
        }
    }
    public class HudChatbox : HudConsole
    {
        static readonly List<HudChatbox> All=new List<HudChatbox>();
        readonly HashSet<eConsoleColorClass> filters=new HashSet<eConsoleColorClass>();
        bool all=true;
        public HudChatbox(){All.Add(this);}
        public void FilterClearAll(){all=false;filters.Clear();}
        public void FilterSetAll(){all=true;}
        public void FilterAddEnabled(eConsoleColorClass kind){filters.Add(kind);}
        public static void SendChatText(string text,eACTextColor color,eConsoleColorClass kind)
        {foreach(var view in All.ToArray())view.Append(text,(int)color,kind);}
        internal static void Receive(string text,int color,eConsoleColorClass kind){foreach(var view in All.ToArray())view.Append(text,color,kind);}
        void Append(string text,int color,eConsoleColorClass kind)
        {if(all||filters.Contains(kind))WriteLineTellParsed(text,kind);}
        internal static int ColorFor(eConsoleColorClass kind)
        {
            switch(kind)
            {
                case eConsoleColorClass.AllegianceChat:return -1207778;
                case eConsoleColorClass.FellowChat:case eConsoleColorClass.OtherTell:return -194;
                case eConsoleColorClass.GlobalChat:return -4924177;
                case eConsoleColorClass.Link:return -16731648;
                case eConsoleColorClass.Magic:return -12665089;
                case eConsoleColorClass.MyMeleeAttack:return -27243;
                case eConsoleColorClass.MyTell:return -2960797;
                case eConsoleColorClass.OpenChat:return -1;
                case eConsoleColorClass.OpenEmote:return -2960697;
                case eConsoleColorClass.OtherMeleeAttack:return -49602;
                case eConsoleColorClass.RareFound:return -33025;
                case eConsoleColorClass.StatRaised:return -12657444;
                case eConsoleColorClass.StatusError:return -65536;
                default:return -8388738;
            }
        }
        public override void Dispose(){All.Remove(this);base.Dispose();}
    }
}

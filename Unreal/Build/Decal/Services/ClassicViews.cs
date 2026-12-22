using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Windows.Forms;
using VirindiViewService;
using VirindiViewService.Controls;
using VirindiViewService.XMLParsers;
using Decal.Interop.Controls;
using Decal.Interop.Inject;

// The SDK bakes the underlying control type into inherited calls, e.g.
// ControlWrapperBase<StaticTextClass>.get_Id(). The managed layer is the
// underlying object, so its type identity travels with the wrapper.
namespace Decal.Interop.Controls
{
    public interface PushButtonClass : Inject.ILayer {}
    public interface ButtonClass : Inject.ILayer {}
    public interface StaticTextClass : Inject.ILayer {}
    public interface EditClass : Inject.ILayer {}
    public interface CheckboxClass : Inject.ILayer {}
    public interface NotebookClass : Inject.ILayer {}
    public interface SliderClass : Inject.ILayer {}
    public interface ProgressClass : Inject.ILayer {}
    public interface ChoiceClass : Inject.ILayer {}
    public interface ListClass : Inject.ILayer {}
}

namespace Decal.Adapter
{
    public class ControlEventArgs : EventArgs { public int Id { get; internal set; } }
    public class CheckBoxChangeEventArgs : ControlEventArgs { public bool Checked { get; internal set; } }
    public class IndexChangeEventArgs : ControlEventArgs { public int Index { get; internal set; } }
    public class TextBoxChangeEventArgs : ControlEventArgs { public string Text { get; internal set; } }
    public class TextBoxEndEventArgs : ControlEventArgs { public bool Success { get; internal set; } }
    public class ListSelectEventArgs : ControlEventArgs { public int Row { get; internal set; } public int Column { get; internal set; } }
}

namespace Decal.Adapter.Wrappers
{
    public partial class PluginHost
    {
        public object GetObject(string path)=>Decal.GetObject(path);
        public object ComFilter(string progId)=>GetObject(@"services\DecalNet.NetService\"+progId);
        public ViewWrapper LoadView(System.Xml.XmlElement xml)=>LoadView(xml.OuterXml);
        public ViewWrapper LoadView(string xml)
        {
            new Decal3XMLParser().Parse(xml,out var spec,out var group);
            return new ViewWrapper(new HudView(spec,group));
        }

        public ViewWrapper LoadViewResource(string name)=>LoadViewResource(name,Service.Plugin);
        public ViewWrapper LoadViewResource(string name,Assembly assembly)
        {
            if(assembly==null)throw new ArgumentNullException(nameof(assembly));
            using(var stream=assembly.GetManifestResourceStream(name)??throw new InvalidDataException("Missing plugin view "+name))
            using(var reader=new StreamReader(stream))return LoadView(reader.ReadToEnd());
        }
        public ViewHandler LoadViewHandler(Type type)
        {
            var handler=(ViewHandler)Activator.CreateInstance(type,this);
            try{ClassicViews.Bind(handler);handler.LoadComplete();return handler;}
            catch{handler.Dispose();throw;}
        }
    }

    public sealed class ViewWrapper : IDisposable
    {
        readonly HudView view;
        internal ViewWrapper(HudView view) { this.view=view; Controls=new ViewControls(view.Controls); }
        public ViewControls Controls { get; }
        public IControl this[string name]=>Controls[name]?.Underlying as IControl;
        public string Title { get{return view.Title;} set{view.Title=value;} }
        public bool Activated { get{return view.Visible;} set{view.Visible=value;} }
        public Rectangle Position { get{return view.Window.Bounds;} set{view.Window.Bounds=value;} }
        public void SetIcon(int id,object library)
        {
            view.Icon=library is string path ? ACImage.FromIconLibrary(id,path) :
                library is int module ? ACImage.FromIconLibrary(id,module) : new ACImage(id);
        }
        public void Dispose(){view.Dispose();}
    }

    public interface IControlWrapper
    {
        int Id {get;}
        object Underlying {get;}
        int ChildCount {get;}
        object ChildById(int id);
        object ChildByIndex(int index);
        void Initialize(object control);
    }
    public abstract class ControlWrapperBase<T> : ClassicControl where T:class
    {
        internal ControlWrapperBase(HudControl control):base(control){}
        protected T Control=>Underlying as T;
    }
    public class ControlWrapper : ControlWrapperBase<IControl>
    {
        internal ControlWrapper(HudControl control):base(control){}
    }
    public abstract class ClassicControl : MarshalByRefObject,IControlWrapper,IControl,ILayer,IDisposable
    {
        protected readonly HudControl control;
        protected ClassicControl(HudControl control)
        {
            this.control=control;
            Widget.Tag=this;
            Widget.Disposed+=(s,e)=>Destroy?.Fire(this,Args());
        }
        protected ControlEventArgs Args()=>new ControlEventArgs {Id=Id};
        public event EventHandler<ControlEventArgs> Destroy;
        protected Control Widget { get{return control.Widget;} }
        public object Underlying {get{return this;}}
        public int ChildCount=>control.Group.ChildrenOf(control).Count;
        public object ChildById(int id)
        {
            foreach(var child in control.Group.ChildrenOf(control))
                if(child.XMLID==id)return ViewControls.Resolve(child);
            return null;
        }
        public object ChildByIndex(int index)=>ViewControls.Resolve(control.Group.ChildrenOf(control)[index]);
        int IControl.get_ID()=>Id;
        int IControl.get_ChildCount()=>ChildCount;
        IControl IControl.get_Child(int position,ePositionType type)
        {
            switch(type)
            {
                case ePositionType.ePositionByIndex:return (IControl)ChildByIndex(position);
                case ePositionType.ePositionByID:return (IControl)ChildById(position);
                default:throw new ArgumentOutOfRangeException(nameof(type));
            }
        }
        void IControl.DestroyChild(int position,ePositionType type)
        {
            var child=((IControl)this).get_Child(position,type) as ClassicControl;
            child?.Dispose();
        }
        public void Initialize(object instance)
        {
            if(instance!=this)throw new InvalidOperationException("A view control is already attached.");
        }
        protected bool Disposed=>Widget.IsDisposed;
        public void Dispose(){Dispose(true);GC.SuppressFinalize(this);}
        protected virtual void Dispose(bool disposing){if(disposing)control.Dispose();}
        global::Decal.Interop.Core.tagRECT global::Decal.Interop.Inject.ILayer.get_Position()
        {var r=Widget.Bounds;return new global::Decal.Interop.Core.tagRECT {left=r.Left,top=r.Top,right=r.Right,bottom=r.Bottom};}
        void global::Decal.Interop.Inject.ILayer.set_Position(ref global::Decal.Interop.Core.tagRECT r)
        {Widget.Bounds=Rectangle.FromLTRB(r.left,r.top,r.right,r.bottom);}
        public int Id {get{return control.XMLID;}}
    }

    public sealed class ViewControls
    {
        readonly ControlGroup group;
        internal ViewControls(ControlGroup group){this.group=group;}
        public IControlWrapper this[string name]=>Resolve(group[name]);
        // The layer and named-control APIs share one wrapper, whichever is used first.
        internal static ClassicControl Resolve(HudControl control)
        {
            if(control==null || control.Widget.IsDisposed)return null;
            if(control.Widget.Tag is ClassicControl existing)return existing;
            switch(control)
            {
                case HudButton push:return new PushButtonWrapper(push);
                case HudImageButton button:return new ButtonWrapper(button);
                case HudTextBox edit:return new TextBoxWrapper(edit);
                case HudStaticText label:return new StaticWrapper(label);
                case HudCheckBox check:return new CheckBoxWrapper(check);
                case HudCombo choice:return new ChoiceWrapper(choice);
                case HudTabView tabs:return new NotebookWrapper(tabs);
                case HudList list:return new ListWrapper(list);
                case HudProgressBar progress:return new ProgressWrapper(progress);
                case LinearPositionControl slider:return new SliderWrapper(slider);
                default:return new ControlWrapper(control);
            }
        }
    }

    internal interface IClassicButton
    {
        void Press();
        void Release(bool accepted);
    }
    public abstract class ClassicButton<T> : ControlWrapperBase<T>,IClassicButton where T:class
    {
        bool pressed;
        protected ClassicButton(HudControl button):base(button)
        {
            Widget.MouseDown+=(s,e)=>{if(e.Button==MouseButtons.Left)Press();};
            Widget.MouseUp+=(s,e)=>{if(e.Button==MouseButtons.Left)Release(false);};
            button.Hit+=(s,e)=>{Press();Release(true);};
            button.DrawStateChange+=(s,e)=>{if(!button.OnScreenNow)Release(false);};
        }
        public void Press()
        {
            if(pressed)return;
            pressed=true;
            Hit?.Fire(this,Args());
        }
        public void Release(bool accepted)
        {
            if(!pressed)return;
            pressed=false;
            Unhit?.Fire(this,Args());
            (accepted?Click:Canceled)?.Fire(this,Args());
        }
        public event EventHandler<ControlEventArgs> Hit,Unhit,Click,Canceled;
    }
    public class PushButtonWrapper : ClassicButton<PushButtonClass>,PushButtonClass
    {
        internal PushButtonWrapper(HudButton button):base(button){}
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
        public Color TextColor {get{return control.Ink??Color.White;}set{control.SetInk(value);}}
        public Color FaceColor {get{return Widget.BackColor;}set{control.SetFace(value);}}
    }
    public class ButtonWrapper : ClassicButton<ButtonClass>,ButtonClass
    {
        readonly HudImageButton button;
        internal ButtonWrapper(HudImageButton button):base(button)
        {
            this.button=button;
        }
        public Color Matte {set{control.SetFace(value);}}
        public int Background {set{button.Image_Background=new ACImage(value);}}
        public void SetImages(int up,int down){button.Image_Up=new ACImage(up);button.Image_Up_Pressing=new ACImage(down);}
        public void SetImages(int up,int down,int background){SetImages(up,down);Background=background;}
    }
    public class StaticWrapper : ControlWrapperBase<StaticTextClass>,StaticTextClass
    {
        internal StaticWrapper(HudStaticText label):base(label){}
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
    }
    public class TextBoxWrapper : ControlWrapperBase<EditClass>,EditClass
    {
        TextBox Box {get{return (TextBox)Widget;}}
        bool editing;
        string original;
        public event EventHandler<ControlEventArgs> Begin;
        internal TextBoxWrapper(HudTextBox edit):base(edit)
        {
            edit.GotFocus+=(s,e)=>StartEdit();
            edit.LostFocus+=(s,e)=>Finish(true);
            edit.Change+=(s,e)=>{
                StartEdit();
                Change?.Fire(this,new TextBoxChangeEventArgs {Id=Id,Text=Text});
            };
            edit.Committed+=Finish;
            Box.KeyDown+=(s,e)=>{
                if(e.KeyCode!=Keys.Enter && e.KeyCode!=Keys.Escape)return;
                Finish(e.KeyCode==Keys.Enter);
                e.SuppressKeyPress=true;
            };
        }
        internal void StartEdit()
        {
            if(editing)return;
            editing=true;
            original=Text;
            Begin?.Fire(this,Args());
        }
        internal void Finish(bool success)
        {
            if(!editing)return;
            if(!success && Text!=original)Text=original;
            editing=false;
            End?.Fire(this,new TextBoxEndEventArgs {Id=Id,Success=success});
        }
        public string Text {get{return Box.Text;}set{Box.Text=value;}}
        public int Caret {get{return Box.SelectionStart;}set{Box.SelectionStart=Math.Max(0,Math.Min(value,Box.TextLength));}}
        public event EventHandler<TextBoxChangeEventArgs> Change;
        public event EventHandler<TextBoxEndEventArgs> End;
    }
    public class CheckBoxWrapper : ControlWrapperBase<CheckboxClass>,CheckboxClass
    {
        readonly HudCheckBox check;
        internal CheckBoxWrapper(HudCheckBox check):base(check)
        {
            this.check=check;
            check.Change+=(s,e)=>Change?.Invoke(this,new CheckBoxChangeEventArgs {Id=Id,Checked=check.Checked});
        }
        public bool Checked {get{return check.Checked;}set{check.Checked=value;}}
        public string Text {get{return check.Text;}set{check.Text=value;}}
        public event EventHandler<CheckBoxChangeEventArgs> Change;
    }
    public class NotebookWrapper : ControlWrapperBase<NotebookClass>,NotebookClass
    {
        readonly HudTabView tabs;
        internal NotebookWrapper(HudTabView tabs):base(tabs)
        {
            this.tabs=tabs;
            tabs.OpenTabChange+=(s,e)=>Change?.Invoke(this,new IndexChangeEventArgs {Id=Id,Index=ActiveTab});
        }
        public int ActiveTab {get{return tabs.CurrentTab;}set{tabs.CurrentTab=value;}}
        public event EventHandler<IndexChangeEventArgs> Change;
    }
    public class SliderWrapper : ControlWrapperBase<SliderClass>,SliderClass
    {
        readonly LinearPositionControl slider;
        internal SliderWrapper(LinearPositionControl slider):base(slider)
        {
            this.slider=slider;
            slider.Changed+=(min,max,pos)=>Change?.Invoke(this,new IndexChangeEventArgs {Id=Id,Index=pos});
        }
        public int Minimum {get{return slider.Min;}set{slider.Min=value;}}
        public int Maximum {get{return slider.Max;}set{slider.Max=value;}}
        public int Position {get{return slider.Position;}set{slider.Position=value;}}
        // The spelling is part of the original SDK.
        public int SliderPostition {get{return slider.Position;}set{slider.Position=value;}}
        public event EventHandler<IndexChangeEventArgs> Change;
    }
    public class ProgressWrapper : ControlWrapperBase<ProgressClass>,ProgressClass
    {
        readonly HudProgressBar progress;
        internal ProgressWrapper(HudProgressBar progress):base(progress){this.progress=progress;}
        public string PreText {get{return progress.PreText;}set{progress.PreText=value;}}
        public int MaxValue {get{return progress.Max;}set{progress.Max=value;}}
        public int Value {get{return progress.Position;}set{progress.Position=value;}}
    }
    public class ChoiceDataIndexer
    {
        internal readonly List<object> Values=new List<object>();
        public object this[int index] {get{return Values[index];}set{Values[index]=value;}}
    }
    public class ChoiceTextIndexer
    {
        readonly HudCombo combo;
        internal ChoiceTextIndexer(HudCombo combo){this.combo=combo;}
        public string this[int index] {get{return ((HudStaticText)combo[index]).Text;}set{((HudStaticText)combo[index]).Text=value;}}
    }
    public class ChoiceWrapper : ControlWrapperBase<ChoiceClass>,ChoiceClass
    {
        readonly HudCombo combo;
        internal ChoiceWrapper(HudCombo combo):base(combo)
        {
            this.combo=combo;
            Text=new ChoiceTextIndexer(combo);
            for(int i=0;i<combo.Count;i++)Data.Values.Add(null);
            ((ComboBox)Widget).DropDown+=(s,e)=>Open();
            combo.Change+=(s,e)=>Change?.Invoke(this,new IndexChangeEventArgs {Id=Id,Index=Selected});
        }
        internal void Open()=>DropDown?.Fire(this,Args());
        public event EventHandler<ControlEventArgs> DropDown;
        public int Count {get{return combo.Count;}}
        public int Selected {get{return combo.Current;}set{combo.Current=value;}}
        public ChoiceTextIndexer Text {get;}
        public ChoiceDataIndexer Data {get;}=new ChoiceDataIndexer();
        public void Add(string text,object data){combo.AddItem(text,data);Data.Values.Add(data);}
        public void Clear(){combo.Clear();Data.Values.Clear();}
        public void Remove(int i){combo.DeleteItem(i);Data.Values.RemoveAt(i);}
        public event EventHandler<IndexChangeEventArgs> Change;
    }
    public class ListColumn
    {
        readonly HudControl cell;
        readonly ColumnHeader header;
        readonly Dictionary<int,object> values=new Dictionary<int,object>();
        internal ListColumn(HudControl cell,ColumnHeader header){this.cell=cell;this.header=header;}
        public int Width {get{return header.Width;}set{header.Width=Math.Max(0,value);}}
        public Color Color {get{return cell.Ink??Color.White;}set{cell.SetInk(value);}}
        public object this[int property]
        {
            get{if(cell is HudCheckBox check && property==0)return check.Checked;return values.TryGetValue(property,out var result)?result:null;}
            set
            {
                values[property]=value;
                if(property!=0)return;
                if(cell is HudStaticText label)label.Text=Convert.ToString(value);
                else if(cell is HudCheckBox check)check.Checked=Convert.ToBoolean(value);
                else if(cell is HudPictureBox picture && value is int icon)picture.Image=new ACImage(icon);
            }
        }
    }
    public class ListRow
    {
        readonly ListColumn[] columns;
        internal ListRow(HudList.HudListRowAccessor row,ListView.ColumnHeaderCollection headers)
        {
            columns=new ListColumn[headers.Count];
            for(int i=0;i<columns.Length;i++)columns[i]=new ListColumn(row[i],headers[i]);
        }
        public ListColumn this[int index] {get{return columns[index];}}
    }
    public class ListWrapper : ControlWrapperBase<ListClass>,ListClass
    {
        readonly HudList list;
        readonly List<ListRow> rows=new List<ListRow>();
        internal ListWrapper(HudList list):base(list)
        {
            this.list=list;
            list.Click+=(s,row,col)=>Selected?.Invoke(this,new ListSelectEventArgs {Id=Id,Row=row,Column=col});
        }
        public event EventHandler<ListSelectEventArgs> Selected;
        public ListRow this[int index] {get{return rows[index];}}
        public int RowCount {get{return list.RowCount;}}
        public int ColCount {get{return list.ColumnCount;}}
        public int ScrollPosition {get{return list.ScrollPosition;}set{list.ScrollPosition=value;}}
        public ListRow Add(){return Insert(RowCount);}
        public ListRow Insert(int index)
        {
            var row=new ListRow(list.InsertRow(index),((ListView)Widget).Columns);
            rows.Insert(index,row);
            return row;
        }
        public void Delete(int index){list.RemoveRow(index);rows.RemoveAt(index);}
        public void Clear(){list.ClearRows();rows.Clear();}
    }
}

using System;
using System.Collections.Generic;
using System.Drawing;
using System.Windows.Forms;
using VirindiViewService;
using VirindiViewService.Controls;
using VirindiViewService.XMLParsers;

namespace Decal.Adapter
{
    public class ControlEventArgs : EventArgs { public int Id { get; internal set; } }
    public class CheckBoxChangeEventArgs : ControlEventArgs { public bool Checked { get; internal set; } }
    public class IndexChangeEventArgs : ControlEventArgs { public int Index { get; internal set; } }
    public class TextBoxChangeEventArgs : ControlEventArgs { public string Text { get; internal set; } }
    public class TextBoxEndEventArgs : TextBoxChangeEventArgs { public bool Success { get; internal set; } }
    public class ListSelectEventArgs : ControlEventArgs { public int Row { get; internal set; } public int Column { get; internal set; } }
}

namespace Decal.Adapter.Wrappers
{
    public partial class PluginHost
    {
        public ViewWrapper LoadView(string xml)
        {
            new Decal3XMLParser().Parse(xml,out var spec,out var group);
            return new ViewWrapper(new HudView(spec,group));
        }

        public ViewWrapper LoadViewResource(string name)
        {
            new Decal3XMLParser().ParseFromResource(name,out var spec,out var group);
            return new ViewWrapper(new HudView(spec,group));
        }
    }

    public sealed class ViewWrapper : IDisposable
    {
        readonly HudView view;
        internal ViewWrapper(HudView view) { this.view=view; Controls=new ViewControls(view.Controls); }
        public ViewControls Controls { get; }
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

    public interface IControlWrapper { int Id { get; } object Underlying {get;} }
    public abstract class ClassicControl : IControlWrapper,global::Decal.Interop.Inject.ILayer
    {
        protected readonly HudControl control;
        protected ClassicControl(HudControl control){this.control=control;}
        protected Control Widget { get{return control.Widget;} }
        public object Underlying {get{return this;}}
        global::Decal.Interop.Core.tagRECT global::Decal.Interop.Inject.ILayer.get_Position()
        {var r=Widget.Bounds;return new global::Decal.Interop.Core.tagRECT {left=r.Left,top=r.Top,right=r.Right,bottom=r.Bottom};}
        void global::Decal.Interop.Inject.ILayer.set_Position(ref global::Decal.Interop.Core.tagRECT r)
        {Widget.Bounds=Rectangle.FromLTRB(r.left,r.top,r.right,r.bottom);}
        public int Id {get{return control.XMLID;}}
    }

    public sealed class ViewControls
    {
        readonly ControlGroup group;
        readonly Dictionary<HudControl,IControlWrapper> wrappers=new Dictionary<HudControl,IControlWrapper>();
        internal ViewControls(ControlGroup group){this.group=group;}
        public IControlWrapper this[string name]
        {
            get
            {
                var control=group[name];
                if(control==null)return null;
                if(wrappers.TryGetValue(control,out var result))return result;
                switch(control)
                {
                    case HudButton push: result=new PushButtonWrapper(push);break;
                    case HudImageButton button: result=new ButtonWrapper(button);break;
                    case HudTextBox edit: result=new TextBoxWrapper(edit);break;
                    case HudStaticText label: result=new StaticWrapper(label);break;
                    case HudCheckBox check: result=new CheckBoxWrapper(check);break;
                    case HudCombo choice: result=new ChoiceWrapper(choice);break;
                    case HudTabView tabs: result=new NotebookWrapper(tabs);break;
                    case HudList list: result=new ListWrapper(list);break;
                    case HudProgressBar progress: result=new ProgressWrapper(progress);break;
                    case LinearPositionControl slider: result=new SliderWrapper(slider);break;
                    default: return null;
                }
                wrappers.Add(control,result);
                return result;
            }
        }
    }

    public class PushButtonWrapper : ClassicControl
    {
        internal PushButtonWrapper(HudButton button):base(button)
        {
            button.Hit+=(s,e)=>{var args=new ControlEventArgs { Id=Id }; Click?.Invoke(this,args);Hit?.Invoke(this,args);};
        }
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
        public Color TextColor {get{return control.Ink??Color.White;}set{control.SetInk(value);}}
        public Color FaceColor {get{return Widget.BackColor;}set{control.SetFace(value);}}
        public event EventHandler<ControlEventArgs> Click,Hit;
    }
    public class ButtonWrapper : ClassicControl
    {
        readonly HudImageButton button;
        internal ButtonWrapper(HudImageButton button):base(button)
        {
            this.button=button;
            button.Hit+=(s,e)=>Click?.Invoke(this,new ControlEventArgs { Id=Id });
        }
        public event EventHandler<ControlEventArgs> Click;
        public Color Matte {set{control.SetFace(value);}}
        public int Background {set{button.Image_Background=new ACImage(value);}}
        public void SetImages(int up,int down){button.Image_Up=new ACImage(up);button.Image_Up_Pressing=new ACImage(down);}
        public void SetImages(int up,int down,int background){SetImages(up,down);Background=background;}
    }
    public class StaticWrapper : ClassicControl
    {
        internal StaticWrapper(HudStaticText label):base(label){}
        public string Text {get{return Widget.Text;}set{Widget.Text=value;}}
    }
    public class TextBoxWrapper : ClassicControl
    {
        TextBox Box {get{return (TextBox)Widget;}}
        internal TextBoxWrapper(HudTextBox edit):base(edit)
        {
            edit.Change+=(s,e)=>Change?.Invoke(this,new TextBoxChangeEventArgs {Id=Id,Text=Text});
            edit.Committed+=ok=>End?.Invoke(this,new TextBoxEndEventArgs {Id=Id,Text=Text,Success=ok});
            Box.KeyDown+=(s,e)=>{
                if(e.KeyCode!=Keys.Enter && e.KeyCode!=Keys.Escape)return;
                End?.Invoke(this,new TextBoxEndEventArgs {Id=Id,Text=Text,Success=e.KeyCode==Keys.Enter});
                e.SuppressKeyPress=true;
            };
        }
        public string Text {get{return Box.Text;}set{Box.Text=value;}}
        public int Caret {get{return Box.SelectionStart;}set{Box.SelectionStart=Math.Max(0,Math.Min(value,Box.TextLength));}}
        public event EventHandler<TextBoxChangeEventArgs> Change;
        public event EventHandler<TextBoxEndEventArgs> End;
    }
    public class CheckBoxWrapper : ClassicControl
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
    public class NotebookWrapper : ClassicControl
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
    public class SliderWrapper : ClassicControl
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
    public class ProgressWrapper : ClassicControl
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
    public class ChoiceWrapper : ClassicControl
    {
        readonly HudCombo combo;
        internal ChoiceWrapper(HudCombo combo):base(combo)
        {
            this.combo=combo;
            Text=new ChoiceTextIndexer(combo);
            for(int i=0;i<combo.Count;i++)Data.Values.Add(null);
            combo.Change+=(s,e)=>Change?.Invoke(this,new IndexChangeEventArgs {Id=Id,Index=Selected});
        }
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
    public class ListWrapper : ClassicControl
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

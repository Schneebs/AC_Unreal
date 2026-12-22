using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Reflection;
using System.Runtime.CompilerServices;
using Decal.Adapter.Wrappers;

namespace Decal.Adapter.Wrappers
{
    public interface IViewHandler
    {
        ViewWrapper DefaultView {get;}
        BindingFlags BindingFlags {get;}
        void LoadView(string name,string resource);
        ViewWrapper GetView(string name);
    }
}

namespace Decal.Adapter
{
    public abstract class ViewBaseAttribute : Attribute
    {
        public string ViewName {get;set;}="Default";
    }
    [AttributeUsage(AttributeTargets.Class,AllowMultiple=true)]
    public sealed class ViewAttribute : ViewBaseAttribute
    {
        public ViewAttribute(string resource){Resource=resource;}
        public string Resource {get;}
    }
    [AttributeUsage(AttributeTargets.Class)]
    public sealed class WireUpControlEventsAttribute : Attribute {}
    [AttributeUsage(AttributeTargets.Method,AllowMultiple=true)]
    public sealed class ControlEventAttribute : ViewBaseAttribute
    {
        public ControlEventAttribute(string control,string eventName){Control=control;EventName=eventName;}
        public string Control {get;}
        public string EventName {get;}
    }
    [AttributeUsage(AttributeTargets.Field)]
    public sealed class ControlReferenceAttribute : ViewBaseAttribute
    {
        public ControlReferenceAttribute(string control){Control=control;}
        public string Control {get;}
    }
    [AttributeUsage(AttributeTargets.Field)]
    public sealed class ControlReferenceArrayAttribute : ViewBaseAttribute
    {
        public ControlReferenceArrayAttribute(params string[] controls){Controls=new Collection<string>(controls);}
        public Collection<string> Controls {get;}
    }

    internal sealed class ClassicViews : Dictionary<string,ViewWrapper>,IDisposable
    {
        internal ViewWrapper Find(string name)=>TryGetValue(name,out var view)?view:null;
        public void Dispose()
        {
            var owned=new List<ViewWrapper>(Values);
            Clear();
            foreach(var view in owned)view.Dispose();
        }

        internal static void Bind(IViewHandler handler)
        {
            var type=handler.GetType();
            bool loaded=false;
            foreach(var view in type.GetCustomAttributes<ViewAttribute>(false))
            {
                try{handler.LoadView(view.ViewName,view.Resource);loaded=true;}
                catch(Exception error){RetailEvent.Report(error);}
            }
            if(!loaded)return;
            // Retail binds event callbacks before it assigns control fields.
            foreach(var method in type.GetMethods(handler.BindingFlags))
            foreach(var binding in method.GetCustomAttributes<ControlEventAttribute>(false))
            {
                try
                {
                    var widget=handler.GetView(binding.ViewName)?.Controls[binding.Control];
                    var hook=widget?.GetType().GetEvent(binding.EventName);
                    if(hook!=null)hook.AddEventHandler(widget,Delegate.CreateDelegate(hook.EventHandlerType,handler,method));
                }
                catch(Exception error){RetailEvent.Report(error);}
            }
            foreach(var field in type.GetFields(handler.BindingFlags))
            {
                try
                {
                    var one=field.GetCustomAttribute<ControlReferenceAttribute>();
                    if(one!=null)
                    {
                        var control=handler.GetView(one.ViewName)?.Controls[one.Control];
                        if(control==null)continue;
                        var property=field.GetCustomAttribute<AccessedThroughPropertyAttribute>();
                        if(property!=null)type.GetProperty(property.PropertyName,handler.BindingFlags)?.SetValue(handler,control);
                        else field.SetValue(handler,control);
                        continue;
                    }
                    var many=field.GetCustomAttribute<ControlReferenceArrayAttribute>();
                    if(many==null || !field.FieldType.IsArray)continue;
                    var element=field.FieldType.GetElementType();
                    var controls=handler.GetView(many.ViewName).Controls;
                    var result=Array.CreateInstance(element,many.Controls.Count);
                    for(int i=0;i<many.Controls.Count;i++)
                    {
                        var control=controls[many.Controls[i]];
                        if(element.IsInstanceOfType(control))result.SetValue(control,i);
                    }
                    field.SetValue(handler,result);
                }
                catch(Exception error){RetailEvent.Report(error);}
            }
        }
    }

    public abstract partial class PluginBase : IViewHandler
    {
        readonly ClassicViews views=new ClassicViews();
        public ViewWrapper DefaultView=>views["Default"];
        public ViewWrapper GetView(string name)=>views.Find(name);
        public void LoadView(string name,string resource)=>views.Add(name,Host.LoadViewResource(resource,GetType().Assembly));
        internal void CloseViews()=>views.Dispose();
    }

    public class ViewHandler : IViewHandler,IDisposable
    {
        readonly ClassicViews views=new ClassicViews();
        public ViewHandler(PluginHost host){Host=host;}
        protected PluginHost Host {get;}
        protected bool IsDisposed {get;private set;}
        public BindingFlags BindingFlags=>BindingFlags.Instance|BindingFlags.Public|BindingFlags.NonPublic;
        public ViewWrapper DefaultView=>views["Default"];
        public ViewWrapper GetView(string name)=>views.Find(name);
        public void LoadView(string name,string resource)=>views.Add(name,Host.LoadViewResource(resource,GetType().Assembly));
        internal void LoadComplete()=>OnLoad();
        protected virtual void OnLoad(){}
        public void Dispose(){Dispose(true);GC.SuppressFinalize(this);}
        protected virtual void Dispose(bool disposing)
        {
            if(IsDisposed)return;
            IsDisposed=true;
            if(disposing)views.Dispose();
        }
    }
}

using System;
using System.Collections.Generic;
using Decal.Adapter.Messages;

namespace Decal.Adapter.Messages
{
    public class AdapterMessageResponseEventArgs : EventArgs
    {
        protected AdapterMessageResponseEventArgs(bool success){Succeeded=success;}
        public bool Succeeded {get;}
        public bool Complete {get;internal set;}
    }

    public class AdapterMessageEventArgs : EventArgs
    {
        readonly List<object> pending=new List<object>();
        internal AdapterMessageEventArgs(){}
        internal bool AcceptingHandlers {get;set;}
        public event EventHandler<AdapterMessageResponseEventArgs> MessageComplete;

        public void AddHandler(object obj)
        {
            if(!AcceptingHandlers)throw new InvalidOperationException("Unable to add handlers at this time");
            if(obj!=null)pending.Add(obj);
        }
        public void SetComplete(object handler,AdapterMessageResponseEventArgs response)
        {
            pending.Remove(handler);
            if(pending.Count==0)response.Complete=true;
            MessageComplete?.Invoke(this,response);
        }
    }
}

namespace Decal.Adapter
{
    public enum DecalExtensionType {Surrogate,Service,InputAction,FileFilter,NetworkFilter,Plugin}
    public class DirectoryResolveEventArgs : EventArgs
    {
        internal DirectoryResolveEventArgs(string path){Path=path;}
        public string Path {get;}
        public object Result {get;set;}
    }

    public abstract partial class Extension
    {
        public DecalExtensionType ExtensionType=>this is PluginBase ? DecalExtensionType.Plugin :
            this is FilterBase ? DecalExtensionType.NetworkFilter : DecalExtensionType.Service;
        public virtual object ComOM=>null;
        protected event EventHandler<DirectoryResolveEventArgs> DirectoryResolve;
        protected event EventHandler<AdapterMessageEventArgs> AdapterMessage
        {
            add{Core.ExtensionMessage+=value;}
            remove{Core.ExtensionMessage-=value;}
        }
        protected void SendAdapterMessage(AdapterMessageEventArgs args)=>Core.DispatchAdapterMessage(args);
        internal object ResolvePath(string path)
        {
            var request=new DirectoryResolveEventArgs(path);
            try{DirectoryResolve?.Invoke(this,request);return request.Result;}
            catch(Exception error){RetailEvent.Report(error);return null;}
        }
    }

    public abstract class ServiceBase : Extension
    {
        protected virtual void OnBeforePlugins(){}
        protected virtual void OnAfterPlugins(){}
        internal void BeforePlugins()=>OnBeforePlugins();
        internal void AfterPlugins()=>OnAfterPlugins();
    }

    public partial class CoreManager
    {
        // Each host owns its registered extension and the built-in services it exposes.
        Extension active;
        internal FilterBase ActiveFilter=>active as FilterBase;
        public static bool ServiceRunning {get;private set;}
        public int QueryKeyBoardMap(string name)=>DesktopContext.Key(name);
        public event EventHandler<EventArgs> ServiceInitComplete,FilterInitComplete;
        public event EventHandler<EventArgs> ServiceTermComplete,FilterTermComplete;
        internal event EventHandler<AdapterMessageEventArgs> ExtensionMessage;
        internal void DispatchAdapterMessage(AdapterMessageEventArgs args)
        {
            bool previous=args.AcceptingHandlers;
            args.AcceptingHandlers=true;
            try{ExtensionMessage?.Fire(this,args);}
            finally{args.AcceptingHandlers=previous;}
        }

        static bool Named(Extension extension,string name)=>extension!=null &&
            (extension.ReferenceName==name || extension.GetType().FullName==name || extension.GetType().AssemblyQualifiedName==name);
        public FilterBase Filter(string name)
        {
            if(active is FilterBase filter && Named(filter,name))return filter;
            return name=="Decal.FileService" || Named(FileService,name) ? FileService : null;
        }
        public T Filter<T>() where T:FilterBase=>active as T ?? FileService as T;
        public ServiceBase Service(string name)=>Named(active,name)?active as ServiceBase:null;
        public T Service<T>() where T:ServiceBase=>active as T;

        internal object Lookup(string path)
        {
            if(String.IsNullOrEmpty(path)||active==null)return null;
            string prefix=active is ServiceBase ? @"services\" : active is FilterBase ?
                @"services\DecalNet.NetService\" : @"plugins\";
            if(!path.StartsWith(prefix,StringComparison.OrdinalIgnoreCase))return null;
            int end=path.IndexOf('\\',prefix.Length);
            string name=path.Substring(prefix.Length,(end<0?path.Length:end)-prefix.Length);
            if(!Named(active,name) && !IsRegistration(name))return null;
            return end<0 ? active.ComOM : active.ResolvePath(path.Substring(end+1));
        }

        bool IsRegistration(string name)
        {
            foreach(var pair in Legacy.Registry.Rows)
            {
                var row=pair.Value;
                if(!row.TryGetValue("Object",out var type) || !Named(active,type as string))continue;
                if(String.Equals(pair.Key,name,StringComparison.OrdinalIgnoreCase) ||
                    (row.TryGetValue("",out var title) && String.Equals(title as string,name,StringComparison.OrdinalIgnoreCase)))return true;
            }
            return false;
        }

        internal void Initialize(Extension extension,string directory)
        {
            ServiceRunning=true;
            try
            {
                if(extension is ServiceBase)StartExtension(extension,directory);
                ServiceInitComplete?.Fire(this,EventArgs.Empty);
                if(extension is FilterBase)StartExtension(extension,directory);
                FilterInitComplete?.Fire(this,EventArgs.Empty);
                (extension as ServiceBase)?.BeforePlugins();
                if(extension is PluginBase)StartExtension(extension,directory);
                PluginInitComplete?.Fire(this,EventArgs.Empty);
            }
            catch
            {
                Terminate();
                throw;
            }
        }

        void StartExtension(Extension extension,string directory)
        {
            active=extension;
            try{extension.Start(directory);}
            catch{active=null;throw;}
        }

        void StopExtension()
        {
            try{active?.Stop();}
            catch(Exception error){RetailEvent.Report(error);}
            finally{active=null;}
        }

        internal void Terminate()
        {
            if(!ServiceRunning)return;
            try
            {
                if(active is PluginBase)StopExtension();
                IDQueue.Stop();
                PluginTermComplete?.Fire(this,EventArgs.Empty);
                (active as ServiceBase)?.AfterPlugins();
                if(active is FilterBase)StopExtension();
                FilterTermComplete?.Fire(this,EventArgs.Empty);
            }
            finally
            {
                try{StopExtension();}
                finally
                {
                    ServiceTermComplete?.Fire(this,EventArgs.Empty);
                    ServiceRunning=false;
                }
            }
        }
    }
}

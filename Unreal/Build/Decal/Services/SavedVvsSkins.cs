using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Xml;
using System.Xml.Linq;
using Microsoft.Win32;

// Read VVS's settings in its native (32-bit) registry view. Only the view
// explicitly marked IsCustomTheme has an override; inherited rows can retain
// a stale ThemeID2 long after the player has changed their global theme.
internal sealed class SavedVvsSkins
{
    const string RegistryPath=@"SOFTWARE\Decal\Services\{DBAC9286-B38D-4570-961F-D4D9349AE3D4}";
    static readonly string[] Order={"Minimalist","Float","Minimalist Transparent","Decal","Minimalist Black","Minimalist Green"};
    readonly string database,directory,library,defaultName;
    readonly int defaultIndex;
    readonly string installedPlugin;
    internal SavedVvsSkins(string plugin){installedPlugin=plugin;}
    internal string Library {get{return installedPlugin==null?library:Discover(installedPlugin).library;}}
    internal SavedVvsSkins(string database,string directory,string library,string defaultName,int defaultIndex)
    {
        this.database=database;this.directory=directory;this.library=library;
        this.defaultName=defaultName;this.defaultIndex=defaultIndex;
    }
    internal static SavedVvsSkins Discover(string plugin)
    {
        string db=null,xml=null,name=null;
        int index=1;
        try
        {
            using(var hive=RegistryKey.OpenBaseKey(RegistryHive.LocalMachine,RegistryView.Registry32))
            using(var key=hive.OpenSubKey(RegistryPath))
            {
                db=key?.GetValue("StoredInfoFile") as string;
                xml=key?.GetValue("XMLThemeDirectory") as string;
                name=key?.GetValue("Theme2") as string;
                if(key?.GetValue("Theme") is int value)index=value;
            }
        }
        catch(UnauthorizedAccessException){}catch(System.Security.SecurityException){}catch(IOException){}
        var roots=new List<string>();
        if(!String.IsNullOrEmpty(db)&&File.Exists(db))roots.Add(Path.GetDirectoryName(Path.GetFullPath(db)));
        if(!String.IsNullOrEmpty(xml)&&Directory.Exists(xml))roots.Add(xml);
        if(!String.IsNullOrEmpty(plugin))roots.Add(Path.Combine(Path.GetDirectoryName(plugin),"..","VirindiViewService"));
        roots.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),"VirindiPlugins","VirindiViewService"));
        roots.Add(Path.Combine(Path.GetPathRoot(Environment.SystemDirectory),"Games","VirindiPlugins","VirindiViewService"));
        if(!File.Exists(db))db=roots.Select(p=>Path.Combine(p,"vvs.s3db")).FirstOrDefault(File.Exists);
        if(!Directory.Exists(xml))xml=roots.FirstOrDefault(Directory.Exists);
        var lib=roots.Select(p=>Path.Combine(p,"VirindiViewService.dll")).FirstOrDefault(File.Exists);
        return new SavedVvsSkins(db,xml,lib,name,index);
    }

    static readonly Lazy<Dictionary<string,XElement>> Stock=new Lazy<Dictionary<string,XElement>>(()=>{
        using(var stream=typeof(SavedVvsSkins).Assembly.GetManifestResourceStream("StockVvsSkins.xml"))
            return XElement.Load(stream).Elements().ToDictionary(x=>(string)x.Attribute("name"),StringComparer.Ordinal);
    });
    static XElement StockDefinition(string name)
    {
        var theme=Stock.Value[name];
        var parent=(string)theme.Attribute("base");
        var combined=parent==null?new XElement("vvstheme"):StockDefinition(parent);
        combined.SetAttributeValue("name",name);
        foreach(var e in theme.Elements())
        {
            var old=combined.Elements().FirstOrDefault(x=>(string)x.Attribute("name")==(string)e.Attribute("name"));
            if(old==null)combined.Add(new XElement(e));else old.ReplaceWith(new XElement(e));
        }
        return combined;
    }
    static bool Recoverable(Exception ex)
    {
        return ex is IOException || ex is UnauthorizedAccessException || ex is XmlException ||
            ex is ArgumentException || ex is BadImageFormatException || ex is System.Security.SecurityException;
    }
    internal VvsSkin Resolve(string assembly,string viewKey)
    {
        if(installedPlugin!=null)return Discover(installedPlugin).Resolve(assembly,viewKey);
        var names=new List<string>(Order);
        var external=new Dictionary<string,KeyValuePair<string,XElement>>(StringComparer.Ordinal);
        if(Directory.Exists(directory))
        {
            try
            {
                foreach(var file in Directory.EnumerateFiles(directory,"*.xml").Take(512))
                {
                    try
                    {
                        using(var reader=XmlReader.Create(file,new XmlReaderSettings{DtdProcessing=DtdProcessing.Prohibit,XmlResolver=null,MaxCharactersInDocument=2*1024*1024}))
                        {
                            reader.MoveToContent();
                            if(!reader.LocalName.Equals("vvstheme",StringComparison.OrdinalIgnoreCase))continue;
                            var root=XElement.Load(reader);
                            var name=(string)root.Attribute("name");
                            if(String.IsNullOrWhiteSpace(name)||name.Length>256||Array.IndexOf(Order,name)>=0||external.ContainsKey(name))continue;
                            names.Add(name);external[name]=new KeyValuePair<string,XElement>(Path.GetDirectoryName(file),root);
                        }
                    }
                    catch(Exception ex) when(Recoverable(ex)){}
                }
            }
            catch(Exception ex) when(Recoverable(ex)){}
        }
        Func<string,int,string> find=(name,index)=>name!=null&&(Stock.Value.ContainsKey(name)||external.ContainsKey(name))?name:
            index>=0&&index<names.Count?names[index]:null;
        var selected=find(defaultName,defaultIndex)??"Float";
        string saved;int id;
        if(!String.IsNullOrEmpty(viewKey)&&ReadOverride(assembly+":"+viewKey,out saved,out id))
            selected=find(saved,id)??selected;
        if(external.TryGetValue(selected,out var custom))
            return new VvsSkin(selected,custom.Value,custom.Key,null,StockDefinition("Float"));
        return new VvsSkin(selected,StockDefinition(selected),null,library,null);
    }

    // Windows ships SQLite with the OS. Avoid loading a player's arbitrary
    // native/provider DLL or creating a new VVS database on a missing path.
    const string Sqlite="winsqlite3.dll";
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_open_v2(byte[] file,out IntPtr db,int flags,IntPtr vfs);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_prepare16_v2(IntPtr db,[MarshalAs(UnmanagedType.LPWStr)]string sql,int length,out IntPtr stmt,IntPtr tail);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_bind_text16(IntPtr stmt,int index,[MarshalAs(UnmanagedType.LPWStr)]string text,int size,IntPtr destructor);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_step(IntPtr stmt);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_column_int(IntPtr stmt,int col);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern IntPtr sqlite3_column_text16(IntPtr stmt,int col);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_finalize(IntPtr stmt);
    [DllImport(Sqlite,CallingConvention=CallingConvention.Cdecl)] static extern int sqlite3_close(IntPtr db);
    internal System.Drawing.Size ReadSize(string key)
    {
        System.Drawing.Size result=System.Drawing.Size.Empty;
        ReadRow(key,new[]{"SELECT UserW,UserH FROM StoredViewInfo WHERE ViewKey=? LIMIT 1"},stmt=>{
            int width=sqlite3_column_int(stmt,0),height=sqlite3_column_int(stmt,1);
            if(width>0 && width<=8192 && height>0 && height<=8192)result=new System.Drawing.Size(width,height);
        });
        return result;
    }
    bool ReadOverride(string key,out string name,out int index)
    {
        string selected=null;int id=-1;
        bool found=ReadRow(key,new[]{"SELECT ThemeID2,ThemeID FROM StoredViewInfo WHERE ViewKey=? AND IsCustomTheme<>0 LIMIT 1",
            "SELECT NULL,ThemeID FROM StoredViewInfo WHERE ViewKey=? AND IsCustomTheme<>0 LIMIT 1"},stmt=>{
            selected=Marshal.PtrToStringUni(sqlite3_column_text16(stmt,0));id=sqlite3_column_int(stmt,1);
        });
        name=selected;index=id;return found;
    }
    bool ReadRow(string key,string[] queries,Action<IntPtr> read)
    {
        if(!File.Exists(database))return false;
        IntPtr db=IntPtr.Zero,stmt=IntPtr.Zero;
        try
        {
            if(sqlite3_open_v2(Encoding.UTF8.GetBytes(database+"\0"),out db,1,IntPtr.Zero)!=0)return false;
            foreach(var query in queries)
            {
                if(sqlite3_prepare16_v2(db,query,-1,out stmt,IntPtr.Zero)==0)break;
                if(stmt!=IntPtr.Zero){sqlite3_finalize(stmt);stmt=IntPtr.Zero;}
            }
            if(stmt==IntPtr.Zero||sqlite3_bind_text16(stmt,1,key,-1,new IntPtr(-1))!=0||sqlite3_step(stmt)!=100)return false;
            read(stmt);
            return true;
        }
        catch(DllNotFoundException){return false;}catch(EntryPointNotFoundException){return false;}
        finally{if(stmt!=IntPtr.Zero)sqlite3_finalize(stmt);if(db!=IntPtr.Zero)sqlite3_close(db);}
    }
}

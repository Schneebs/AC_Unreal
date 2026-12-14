using System;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;

namespace Legacy
{
    public static class Integrator
    {
        internal static Func<string,IPAddress[]> Resolver=Dns.GetHostAddresses;
        // Integrator checks for an empty address list on the UI thread. A DNS
        // exception escaping its worker thread terminates the .NET process.
        public static IPAddress[] GetHostAddresses(string host)
        {
            try{return Resolver(host);}
            catch(SocketException){return new IPAddress[0];}
        }

        internal static void PrepareProfile(string profile)
        {
            CreateSchema(Path.Combine(profile,"settings.sqlite"),
                "CREATE TABLE IF NOT EXISTS Settings (Data BLOB, Name TEXT);"+
                "CREATE UNIQUE INDEX IF NOT EXISTS Ind_Name ON Settings(Name ASC);");
            CreateSchema(Path.Combine(profile,"seenobjs.sqlite"),
                "CREATE TABLE IF NOT EXISTS SentGameObjects (LandCell NUMERIC, Name TEXT, ObjectClass NUMERIC);"+
                "CREATE INDEX IF NOT EXISTS SentGameObjects_indLC ON SentGameObjects(LandCell ASC);");
        }

        [DllImport("winsqlite3.dll",CallingConvention=CallingConvention.Cdecl)]
        static extern int sqlite3_open_v2(byte[] path,out IntPtr db,int flags,IntPtr vfs);
        [DllImport("winsqlite3.dll",CallingConvention=CallingConvention.Cdecl)]
        static extern int sqlite3_exec(IntPtr db,byte[] sql,IntPtr callback,IntPtr context,IntPtr error);
        [DllImport("winsqlite3.dll",CallingConvention=CallingConvention.Cdecl)]
        static extern int sqlite3_close(IntPtr db);
        static void CreateSchema(string path,string schema)
        {
            IntPtr db=IntPtr.Zero;
            try
            {
                if(sqlite3_open_v2(Encoding.UTF8.GetBytes(path+"\0"),out db,6,IntPtr.Zero)!=0 ||
                    sqlite3_exec(db,Encoding.UTF8.GetBytes("PRAGMA busy_timeout=3000;BEGIN;"+schema+"COMMIT;\0"),IntPtr.Zero,IntPtr.Zero,IntPtr.Zero)!=0)
                    throw new IOException("Unable to initialize Integrator's database: "+path);
            }
            finally{if(db!=IntPtr.Zero)sqlite3_close(db);}
        }
    }
}

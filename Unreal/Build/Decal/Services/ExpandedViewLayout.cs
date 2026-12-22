using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using VirindiViewService.Controls;
using Row = System.Collections.Generic.Dictionary<string,object>;

// Use space beyond the plugin's own layout limits. Coordinates come from the current
// VVS frame on every pass, so tab changes, shrinking and restoring never accumulate offsets.
internal static class ExpandedViewLayout
{
    static Rectangle Bounds(Row row)
    {
        return new Rectangle((int)row["x"],(int)row["y"],(int)row["w"],(int)row["h"]);
    }

    // Pick the text column under the expansion point. For the primary grid, use its
    // widest text column. The same point moves sibling headers and footer controls.
    static int FindColumn(Row row,HudList list,int? at,out int middle)
    {
        var widths=(int[])row["widths"];
        int x=(int)row["x"]+list.WPaddingOuter, best=-1;
        middle=x;
        for(int i=0;i<widths.Length;i++)
        {
            int right=x+widths[i];
            if(list.IsTextColumn(i) && (!at.HasValue || (at>=x && at<right)) &&
                (best<0 || widths[i]>widths[best]))
            {
                best=i;
                middle=x+widths[i]/2;
            }
            x=right+list.WPadding;
        }
        return best;
    }

    static int Map(int edge,int split,int extra){return edge>split?edge+extra:edge;}

    internal static void Apply(List<Row> rows,Dictionary<int,HudControl> controls,Size extra)
    {
        var list=rows.Where(r=>(string)r["kind"]=="list").OrderByDescending(r=>(int)r["w"]).FirstOrDefault();
        var primary=list??rows.FirstOrDefault(r=>(string)r["kind"]=="choice");
        if(primary==null)return;
        var area=Bounds(primary);
        int x=area.Left+area.Width/2,y=area.Top+area.Height/2;
        if(list!=null && FindColumn(list,(HudList)controls[(int)list["id"]],null,out int columnMiddle)>=0)
            x=Math.Max(area.Left,Math.Min(area.Right-1,columnMiddle));
        // A single-line dropdown uses extra height for the open menu.
        int dy=list!=null?extra.Height:0;
        foreach(var row in rows)
        {
            var b=Bounds(row);
            string kind=(string)row["kind"];
            bool wide=kind=="list"||kind=="choice"||kind=="edit"||kind=="label"||kind=="panel"||kind=="tabs";
            bool tall=kind=="list"||kind=="panel";
            int left=Map(b.Left,x,extra.Width),top=Map(b.Top,y,dy);
            int width=wide?Map(b.Right,x,extra.Width)-left:b.Width;
            int height=tall?Map(b.Bottom,y,dy)-top:b.Height;
            if(kind=="list" && width>b.Width)
            {
                int column=FindColumn(row,(HudList)controls[(int)row["id"]],x,out _);
                if(column>=0)((int[])row["widths"])[column]+=width-b.Width;
            }
            row["x"]=left;row["y"]=top;row["w"]=width;row["h"]=height;
            if(row.TryGetValue("clip",out var raw))
            {
                var clip=(int[])raw;
                var transformed=Rectangle.FromLTRB(Map(clip[0],x,extra.Width),Map(clip[1],y,dy),
                    Map(clip[0]+clip[2],x,extra.Width),Map(clip[1]+clip[3],y,dy));
                var visible=Rectangle.Intersect(transformed,new Rectangle(left,top,width,height));
                row["clip"]=new[]{visible.X,visible.Y,visible.Width,visible.Height};
            }
        }
    }
}

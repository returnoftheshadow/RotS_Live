#ifndef ROTS_TESTS_OBJ2HTML_CATALOG_HTML_H
#define ROTS_TESTS_OBJ2HTML_CATALOG_HTML_H

#include <string_view>

// Byte-for-byte sections of the immortal's catalogue for the ObjectSkins prototypes.
namespace catalog_html {

inline constexpr std::string_view HEADER = R"html(<HTML>
<HEAD>
<STYLE>
     body {background-color: black}
     body {color: white}
     td {font-size: small}
     th {font-size: x-small}
</STYLE>
</HEAD>

<BODY>
)html";

inline constexpr std::string_view WEAPONS = R"html(
<BR> <BR>
<CENTER>
<H2> One-handed Whips and Flails </H2>
<TABLE BORDER=0 CELLPADDING=4 CELLSPACING=1>
     <TR ALIGN=RIGHT>
          <TH> Vnum </TH>
          <TH ALIGN=LEFT> Item Name </TH>
          <TH> OB </TH>
          <TH> PB </TH>
          <TH> Bulk </TH>
          <TH> Type </TH>
          <TH> Damage </TH>
          <TH> Weight </TH>
          <TH> Value </TH>
          <TH> Level </TH>
          <TH> Material </TH>
          <TH ALIGN=LEFT> Affections </TH>
     </TR>
     <TR ALIGN=RIGHT>
         <TD> 4512 </TD>
         <TD ALIGN=LEFT> text 4512 </TD>
          <TD> 7 </TD>
          <TD> 0 </TD>
          <TD> 0 </TD>
          <TD> whip </TD>
          <TD> 1.8 </TD>
         <TD> 5 </TD>
         <TD> 100 </TD>
         <TD> 0 </TD>
         <TD> metal </TD>
          <TD ALIGN=LEFT> +2 OB </TD>
     </TR>
     <TR ALIGN=RIGHT>
         <TD> 4513 </TD>
         <TD ALIGN=LEFT> &nbsp;&nbsp;- text 4513 <I>(#4512)</I> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> 250 </TD>
         <TD> </TD>
         <TD> metal </TD>
          <TD ALIGN=LEFT> </TD>
     </TR>
     <TR ALIGN=RIGHT>
         <TD> 4514 </TD>
         <TD ALIGN=LEFT> &nbsp;&nbsp;- text 4514 <I>(#4512)</I> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> </TD>
         <TD> 100 </TD>
         <TD> </TD>
         <TD> metal </TD>
          <TD ALIGN=LEFT> </TD>
     </TR>
</TABLE>
</CENTER>
)html";

inline constexpr std::string_view KEYS = R"html(
<BR> <BR>
<CENTER>
<H2> Keys </H2>
<TABLE BORDER=0 CELLPADDING=4 CELLSPACING=1>
     <TR ALIGN=RIGHT>
          <TH> Vnum </TH>
          <TH ALIGN=LEFT> Item Name </TH>
          <TH> Weight </TH>
          <TH> Value </TH>
          <TH> Level </TH>
          <TH> Material </TH>
          <TH ALIGN=LEFT> Affections </TH>
     </TR>
     <TR ALIGN=RIGHT>
         <TD> 4600 </TD>
         <TD ALIGN=LEFT> text 4600 </TD>
         <TD> 0 </TD>
         <TD> 0 </TD>
         <TD> 0 </TD>
         <TD> Usual stuff </TD>
          <TD ALIGN=LEFT> </TD>
     </TR>
</TABLE>
</CENTER>
)html";

inline constexpr std::string_view PROBLEMS = R"html(
<BR> <BR>
<CENTER>
<H2> Problem Objects </H2>
<TABLE BORDER=0 CELLPADDING=4 CELLSPACING=1>
     <TR ALIGN=RIGHT>
          <TH> Vnum </TH>
          <TH ALIGN=LEFT> Item Name </TH>
          <TH ALIGN=LEFT> Problem </TH>
     </TR>
     <TR ALIGN=RIGHT>
         <TD> 4512 </TD>
         <TD ALIGN=LEFT> text 4512 </TD>
         <TD ALIGN=LEFT> <FONT COLOR=RED> bulk 12 fits no one- or two-handed table </FONT> </TD>
     </TR>
     <TR ALIGN=RIGHT>
         <TD> 4513 </TD>
         <TD ALIGN=LEFT> &nbsp;&nbsp;- text 4513 </TD>
         <TD ALIGN=LEFT> <FONT COLOR=RED> skin of 4512 </FONT> </TD>
     </TR>
</TABLE>
</CENTER>
)html";

inline constexpr std::string_view FOOTER = "</BODY>\n</HTML>\n";

} // namespace catalog_html

#endif // ROTS_TESTS_OBJ2HTML_CATALOG_HTML_H

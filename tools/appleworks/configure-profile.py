#!/usr/bin/env python3
"""Apply the AppleWorks 6 interface settings to a LibreOffice profile.

The settings are merged into user/registrymodifications.xcu, so the user's
other LibreOffice preferences are kept.  Running the installer again reapplies
the AppleWorks choices.

usage: configure-profile.py [--profile DIR]
"""
import argparse
import re
import shutil
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.sax.saxutils import escape

OOR = "http://openoffice.org/2001/registry"
NS = {"oor": OOR}
MENU_NS = "http://openoffice.org/2001/menu"
SCRIPT_NS = "http://openoffice.org/2000/script"
LIBRARY_NS = "http://openoffice.org/2000/library"
XLINK_NS = "http://www.w3.org/1999/xlink"

FRAME_MACROS = (
    ("Spreadsheet", "InsertSpreadsheet"),
    ("Database", "InsertDatabase"),
    ("Drawing", "InsertDrawing"),
    ("Painting", "InsertPainting"),
    ("Presentation", "InsertPresentation"),
    ("Delete Frame", "DeleteFrame"),
)

BASIC_MODULE = r'''REM  *****  BASIC  *****

Sub InsertSpreadsheet
  InsertFrame "47BBB4CB-CE4C-4E80-A591-42D9AE74950F", "Spreadsheet", "sheet"
End Sub

Sub InsertDatabase
  InsertFrame "47BBB4CB-CE4C-4E80-A591-42D9AE74950F", "Database (list)", "database"
End Sub

Sub InsertDrawing
  InsertFrame "4BAB8970-8A3B-45B3-991C-CBEEAC6BD5E3", "Drawing", "drawing"
End Sub

Sub InsertPainting
  InsertFrame "4BAB8970-8A3B-45B3-991C-CBEEAC6BD5E3", "Painting", "painting"
End Sub

Sub InsertPresentation
  InsertFrame "9176E48A-637A-4D1F-803B-99D9BFAC1047", "Presentation", "presentation"
End Sub

Sub InsertFrame(clsid As String, heading As String, kind As String)
  Dim doc As Object, text As Object, cursor As Object
  Dim frame As Object, model As Object, ext As Object
  doc = ThisComponent
  If Not doc.supportsService("com.sun.star.text.TextDocument") Then
    MsgBox "Frames can only be inserted into a text document."
    Exit Sub
  End If
  text = doc.getText()
  cursor = doc.getCurrentController().getViewCursor()
  text.insertString(cursor, heading & Chr(10), False)
  frame = doc.createInstance("com.sun.star.text.TextEmbeddedObject")
  frame.CLSID = clsid
  frame.AnchorType = com.sun.star.text.TextContentAnchorType.AS_CHARACTER
  frame.Width = 16000
  frame.Height = 3800
  text.insertTextContent(cursor, frame, False)
  model = frame.getEmbeddedObject()
  If Not IsNull(model) Then
    If kind = "sheet" Then
      FillSheet model
    ElseIf kind = "database" Then
      FillDatabase model
    ElseIf kind = "painting" Then
      FillPainting model
    Else
      AddLabel model, heading
    End If
    If clsid <> "47BBB4CB-CE4C-4E80-A591-42D9AE74950F" Then
      ext = frame.getExtendedControlOverEmbeddedObject()
      ext.setVisualAreaSize(1, MakeSize(16000, 3800))
    End If
  End If
  text.insertString(cursor, Chr(10), False)
  On Error Resume Next
  doc.getCurrentController().select(frame)
  On Error Goto 0
End Sub

Sub FillSheet(model As Object)
  Dim sheet As Object, cell As Object, i As Integer
  Dim headers As Variant
  sheet = model.getSheets().getByIndex(0)
  sheet.getColumns().getByIndex(0).Width = 4000
  sheet.getColumns().getByIndex(1).Width = 2500
  sheet.getColumns().getByIndex(2).Width = 2000
  headers = Array("Item", "Quantity", "Price")
  For i = 0 To 2
    cell = sheet.getCellByPosition(i, 0)
    cell.setString(headers(i))
    cell.CharHeight = 7.5
  Next i
  cell = sheet.getCellByPosition(0, 1)
  cell.setString("Double-click to edit")
  cell.CharHeight = 7.5
End Sub

Sub FillDatabase(model As Object)
  Dim sheet As Object, cell As Object, i As Integer
  Dim headers As Variant, first As Variant, second As Variant
  sheet = model.getSheets().getByIndex(0)
  sheet.getColumns().getByIndex(0).Width = 3500
  sheet.getColumns().getByIndex(1).Width = 3000
  sheet.getColumns().getByIndex(2).Width = 2000
  headers = Array("Name", "City", "Phone")
  first = Array("Ada Lovelace", "London", "555-0100")
  second = Array("Grace Hopper", "New York", "555-0101")
  For i = 0 To 2
    cell = sheet.getCellByPosition(i, 0)
    cell.setString(headers(i))
    cell.CharHeight = 7.5
    cell = sheet.getCellByPosition(i, 1)
    cell.setString(first(i))
    cell.CharHeight = 7.5
    cell = sheet.getCellByPosition(i, 2)
    cell.setString(second(i))
    cell.CharHeight = 7.5
  Next i
End Sub

Sub FillPainting(model As Object)
  Dim page As Object, rect As Object, ellipse As Object
  page = model.getDrawPages().getByIndex(0)
  page.Width = 16000
  page.Height = 3800
  SetPageMargins model
  rect = model.createInstance("com.sun.star.drawing.RectangleShape")
  rect.Position = MakePoint(500, 500)
  rect.Size = MakeSize(9000, 2000)
  rect.FillStyle = com.sun.star.drawing.FillStyle.SOLID
  rect.FillColor = 13428223
  rect.LineStyle = com.sun.star.drawing.LineStyle.NONE
  page.add(rect)
  rect.getText().setString("Painting frame" & Chr(10) & "Double-click to edit")
  ellipse = model.createInstance("com.sun.star.drawing.EllipseShape")
  ellipse.Position = MakePoint(10200, 600)
  ellipse.Size = MakeSize(2400, 1800)
  ellipse.FillStyle = com.sun.star.drawing.FillStyle.SOLID
  ellipse.FillColor = 16770713
  ellipse.LineStyle = com.sun.star.drawing.LineStyle.NONE
  page.add(ellipse)
End Sub

Sub AddLabel(model As Object, heading As String)
  Dim page As Object, shape As Object
  page = model.getDrawPages().getByIndex(0)
  page.Width = 16000
  page.Height = 3800
  SetPageMargins model
  shape = model.createInstance("com.sun.star.drawing.TextShape")
  shape.Position = MakePoint(1000, 1000)
  shape.Size = MakeSize(10000, 2000)
  page.add(shape)
  shape.getText().setString(heading & " frame" & Chr(10) & "Double-click to edit")
End Sub

Sub SetPageMargins(model As Object)
  Dim styles As Object, style As Object
  On Error Resume Next
  styles = model.getStyleFamilies().getByName("PageStyles")
  style = styles.getByName("Default")
  If IsNull(style) Then style = styles.getByIndex(0)
  style.LeftMargin = 0
  style.RightMargin = 0
  style.TopMargin = 0
  style.BottomMargin = 0
  On Error Goto 0
End Sub

Function MakePoint(x As Long, y As Long) As Object
  Dim point As Object
  point = CreateUnoStruct("com.sun.star.awt.Point")
  point.X = x
  point.Y = y
  MakePoint = point
End Function

Function MakeSize(width As Long, height As Long) As Object
  Dim size As Object
  size = CreateUnoStruct("com.sun.star.awt.Size")
  size.Width = width
  size.Height = height
  MakeSize = size
End Function

Sub DeleteFrame
  Dim doc As Object, selection As Object
  doc = ThisComponent
  If Not doc.supportsService("com.sun.star.text.TextDocument") Then
    MsgBox "Frames can only be deleted from a text document."
    Exit Sub
  End If
  selection = doc.getCurrentSelection()
  If Not IsArray(selection) Then
    If Not IsNull(selection) Then
      If selection.supportsService("com.sun.star.text.TextEmbeddedObject") Then
        RemoveFrame doc, selection
        Exit Sub
      End If
    End If
  End If
  MsgBox "Select a frame first, then choose Delete Frame."
End Sub

Sub RemoveFrame(doc As Object, obj As Object)
  doc.getText().removeTextContent(obj)
End Sub
'''

TOOLBAR_PATH = "/org.openoffice.Office.UI.ToolbarMode"
APPLICATION = TOOLBAR_PATH + "/Applications/org.openoffice.Office.UI.ToolbarMode:Application['{}']"
SINGLE_MODE = (APPLICATION +
               "/Modes/org.openoffice.Office.UI.ToolbarMode:ModeEntry['Single']")
WRITER_FACTORY = ("/org.openoffice.Setup/Office/Factories/"
                  "org.openoffice.Setup:Factory['com.sun.star.text.TextDocument']")

# AppleWorks has one menu bar, not LibreOffice's module-specific extras.
# Keep the familiar File/Edit/Format/Window/Help set and the module's main
# command menu (Tools for Writer/Calc/Draw, plus Slide Show for Impress).
MENUBAR_KEEP = {
    "swriter": {".uno:PickList", ".uno:EditMenu", ".uno:FormatMenu",
                ".uno:ToolsMenu", ".uno:WindowList", ".uno:HelpMenu"},
    "scalc": {".uno:PickList", ".uno:EditMenu", ".uno:FormatMenu",
              ".uno:ToolsMenu", ".uno:WindowList", ".uno:HelpMenu"},
    "simpress": {".uno:PickList", ".uno:EditMenu", ".uno:FormatMenu",
                 ".uno:SlideShowMenu", ".uno:ToolsMenu", ".uno:WindowList",
                 ".uno:HelpMenu"},
    "sdraw": {".uno:PickList", ".uno:EditMenu", ".uno:FormatMenu",
              ".uno:ToolsMenu", ".uno:WindowList", ".uno:HelpMenu"},
}

# (path, property, value)
SETTINGS = [
    ("/org.openoffice.Office.Common/Misc", "FirstRun", "false"),
    ("/org.openoffice.Office.Common/Misc", "LastTipOfTheDayShown", "999999"),
    ("/org.openoffice.Office.Common/Misc", "UseSystemFileDialog", "true"),
    ("/org.openoffice.Office.Common/Misc", "SymbolStyle", "colibre"),
    (TOOLBAR_PATH, "ActiveWriter", "Single"),
    (TOOLBAR_PATH, "ActiveCalc", "Single"),
    (TOOLBAR_PATH, "ActiveImpress", "Single"),
    (TOOLBAR_PATH, "ActiveDraw", "Single"),
    (APPLICATION.format("Writer"), "Active", "Single"),
    (APPLICATION.format("Calc"), "Active", "Single"),
    (APPLICATION.format("Impress"), "Active", "Single"),
    (APPLICATION.format("Draw"), "Active", "Single"),
    (SINGLE_MODE.format("Writer"), "HasMenubar", "true"),
    (SINGLE_MODE.format("Calc"), "HasMenubar", "true"),
    (SINGLE_MODE.format("Impress"), "HasMenubar", "true"),
    (SINGLE_MODE.format("Draw"), "HasMenubar", "true"),
]


def items_for(root, path):
    # registrymodifications.xcu uses unprefixed item/prop/value elements;
    # only the attributes and the oor:items root are in the OOR namespace.
    return [item for item in root.findall("item")
            if item.get("{%s}path" % OOR) == path]


def apply_setting(root, path, name, value):
    items = items_for(root, path)
    if not items:
        item = ET.SubElement(root, "item")
        item.set("{%s}path" % OOR, path)
        items = [item]
    found = False
    for item in items:
        for prop in item.findall("prop"):
            if prop.get("{%s}name" % OOR) != name:
                continue
            text = prop.find("value")
            if text is None:
                text = ET.SubElement(prop, "value")
            text.text = value
            found = True
    if not found:
        prop = ET.SubElement(items[0], "prop")
        prop.set("{%s}name" % OOR, name)
        prop.set("{%s}op" % OOR, "fuse")
        text = ET.SubElement(prop, "value")
        text.text = value


def install_macros(profile):
    basic = profile / "user" / "basic"
    library = basic / "AppleWorks"
    library.mkdir(parents=True, exist_ok=True)
    module = library / "Module1.xba"
    module.write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!DOCTYPE script:module PUBLIC "-//OpenOffice.org//DTD '
        'OfficeDocument 1.0//EN" "module.dtd">\n'
        f'<script:module xmlns:script="{SCRIPT_NS}" script:name="Module1" '
        f'script:language="StarBasic">{escape(BASIC_MODULE)}'
        '</script:module>\n', encoding="utf-8")
    (library / "script.xlb").write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!DOCTYPE library:library PUBLIC "-//OpenOffice.org//DTD '
        'OfficeDocument 1.0//EN" "library.dtd">\n'
        f'<library:library xmlns:library="{LIBRARY_NS}" '
        'library:name="AppleWorks" library:readonly="false" '
        'library:passwordprotected="false">\n'
        ' <library:element library:name="Module1"/>\n'
        '</library:library>\n', encoding="utf-8")
    (library / "dialog.xlb").write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!DOCTYPE library:library PUBLIC "-//OpenOffice.org//DTD '
        'OfficeDocument 1.0//EN" "library.dtd">\n'
        f'<library:library xmlns:library="{LIBRARY_NS}" '
        'library:name="AppleWorks" library:readonly="false" '
        'library:passwordprotected="false">\n'
        '</library:library>\n', encoding="utf-8")

    xlc = basic / "script.xlc"
    if xlc.is_file():
        try:
            tree = ET.parse(xlc)
        except ET.ParseError:
            return False
        root = tree.getroot()
    else:
        root = ET.Element("{%s}libraries" % LIBRARY_NS)
        tree = ET.ElementTree(root)
        if (basic / "Standard" / "script.xlb").is_file():
            standard = ET.SubElement(root, "{%s}library" % LIBRARY_NS)
            standard.set("{%s}name" % LIBRARY_NS, "Standard")
            standard.set("{%s}href" % XLINK_NS,
                         "$(USER)/basic/Standard/script.xlb/")
            standard.set("{%s}type" % XLINK_NS, "simple")
            standard.set("{%s}link" % LIBRARY_NS, "false")
    for element in root.findall("{%s}library" % LIBRARY_NS):
        if element.get("{%s}name" % LIBRARY_NS) == "AppleWorks":
            return True
    entry = ET.SubElement(root, "{%s}library" % LIBRARY_NS)
    entry.set("{%s}name" % LIBRARY_NS, "AppleWorks")
    entry.set("{%s}href" % XLINK_NS,
              "$(USER)/basic/AppleWorks/script.xlb/")
    entry.set("{%s}type" % XLINK_NS, "simple")
    entry.set("{%s}link" % LIBRARY_NS, "false")
    ET.register_namespace("library", LIBRARY_NS)
    ET.register_namespace("xlink", XLINK_NS)
    tree.write(xlc, encoding="UTF-8", xml_declaration=True)
    return True


def add_frames_menu(root):
    tools = None
    for child in root:
        if (child.tag == "{%s}menu" % MENU_NS and
                child.get("{%s}id" % MENU_NS) == ".uno:ToolsMenu"):
            tools = child
            break
    if tools is None:
        return
    popup = tools.find("{%s}menupopup" % MENU_NS)
    if popup is None:
        return
    for element in popup:
        if (element.get("{%s}id" % MENU_NS) ==
                ".uno:AppleWorksFramesMenu"):
            return
    submenu = ET.Element("{%s}menu" % MENU_NS)
    submenu.set("{%s}id" % MENU_NS, ".uno:AppleWorksFramesMenu")
    submenu.set("{%s}label" % MENU_NS, "Frames")
    subpopup = ET.SubElement(submenu, "{%s}menupopup" % MENU_NS)
    for label, macro in FRAME_MACROS:
        if macro == "DeleteFrame":
            ET.SubElement(subpopup, "{%s}menuseparator" % MENU_NS)
        item = ET.SubElement(subpopup, "{%s}menuitem" % MENU_NS)
        item.set("{%s}id" % MENU_NS,
                 "vnd.sun.star.script:AppleWorks.Module1."
                 f"{macro}?language=Basic&location=application")
        item.set("{%s}label" % MENU_NS, label)
    index = len(popup)
    for position, child in enumerate(popup):
        if (child.get("{%s}id" % MENU_NS) ==
                ".uno:WordCountDialog"):
            index = position + 1
            break
    popup.insert(index, submenu)


def module_config_root():
    soffice = shutil.which("soffice")
    if soffice:
        candidate = (Path(soffice).resolve().parent.parent /
                     "share" / "config" / "soffice.cfg" / "modules")
        if candidate.is_dir():
            return candidate
    for candidate in (Path("/usr/lib/libreoffice/share/config/soffice.cfg/modules"),
                      Path("/usr/share/libreoffice/share/config/soffice.cfg/modules")):
        if candidate.is_dir():
            return candidate
    return None


def install_menubars(profile):
    modules = module_config_root()
    if modules is None:
        return 0
    made = 0
    for module, keep in MENUBAR_KEEP.items():
        source = modules / module / "menubar" / "menubar.xml"
        if not source.is_file():
            continue
        target = (profile / "user" / "config" / "soffice.cfg" / "modules" /
                  module / "menubar" / "menubar.xml")
        target.parent.mkdir(parents=True, exist_ok=True)
        try:
            tree = ET.parse(source)
        except ET.ParseError:
            continue
        root = tree.getroot()
        for child in list(root):
            if (child.tag == "{http://openoffice.org/2001/menu}menu" and
                    child.get("{http://openoffice.org/2001/menu}id") not in keep):
                root.remove(child)
        # AppleWorks has Arrange at the top level.  LibreOffice defines it
        # inside Format; move that submenu out and keep its commands.
        arrange = None
        for element in root.iter():
            if (element.tag == "{http://openoffice.org/2001/menu}menu" and
                    element.get("{http://openoffice.org/2001/menu}id") ==
                    ".uno:ArrangeMenu"):
                arrange = element
                break
        if arrange is not None:
            for parent in root.iter():
                for child in list(parent):
                    if child is arrange:
                        parent.remove(child)
                        break
            tools = None
            for child in root:
                if (child.tag == "{http://openoffice.org/2001/menu}menu" and
                        child.get("{http://openoffice.org/2001/menu}id") ==
                        ".uno:ToolsMenu"):
                    tools = child
                    break
            index = list(root).index(tools) if tools is not None else len(root)
            root.insert(index, arrange)
        if module == "swriter":
            add_frames_menu(root)
        ET.register_namespace("menu", MENU_NS)
        tree.write(target, encoding="UTF-8", xml_declaration=True)
        made += 1
    return made


def normalise_root(text):
    start = text.find("<oor:items")
    end = text.find(">", start)
    if start < 0 or end < 0:
        return text
    tag = text[start:end]
    tag = re.sub(r'\s+xmlns:xs="[^"]*"', "", tag)
    tag = re.sub(r'\s+xmlns:xsi="[^"]*"', "", tag)
    tag = tag.rstrip() + (
        ' xmlns:xs="http://www.w3.org/2001/XMLSchema"'
        ' xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance"')
    return text[:start] + tag + text[end:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", default="~/.config/libreoffice-appleworks",
                        help="LibreOffice user profile")
    args = parser.parse_args()

    profile = Path(args.profile).expanduser()
    user = profile / "user"
    user.mkdir(parents=True, exist_ok=True)
    path = user / "registrymodifications.xcu"
    if path.is_file():
        try:
            path.write_text(normalise_root(path.read_text(encoding="utf-8")),
                            encoding="utf-8")
            tree = ET.parse(path)
            root = tree.getroot()
        except (ET.ParseError, OSError) as exc:
            sys.exit(f"configure-profile: {path}: {exc}")
        backup = user / "registrymodifications.xcu.before-appleworks"
        if not backup.exists():
            shutil.copy2(path, backup)
    else:
        root = ET.Element("{%s}items" % OOR)
        tree = ET.ElementTree(root)

    ET.register_namespace("oor", OOR)
    ET.register_namespace("xs", "http://www.w3.org/2001/XMLSchema")
    ET.register_namespace("xsi", "http://www.w3.org/2001/XMLSchema-instance")
    settings = list(SETTINGS)
    template = profile / "user" / "template" / "appleworks-writer.ott"
    if template.is_file():
        settings += [
            (WRITER_FACTORY, "ooSetupFactoryTemplateFile", template.as_uri()),
            (WRITER_FACTORY, "ooSetupFactorySystemDefaultTemplateChanged", "true"),
        ]
    for setting_path, name, value in settings:
        apply_setting(root, setting_path, name, value)

    tree.write(path, encoding="UTF-8", xml_declaration=True)
    menu_count = install_menubars(profile)
    if menu_count:
        print(f"configure-profile: trimmed {menu_count} module menu bars")
    if install_macros(profile):
        print("configure-profile: installed the AppleWorks frame macros")
    # ElementTree drops namespace declarations that are only used in
    # attribute values (oor:type="xs:boolean"), and it may already add xsi.
    path.write_text(normalise_root(path.read_text(encoding="utf-8")),
                    encoding="utf-8")
    print(f"configure-profile: AppleWorks interface settings written to {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

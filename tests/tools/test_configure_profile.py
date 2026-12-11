import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

OOR = "http://openoffice.org/2001/registry"
tool = sys.argv[1]

profile = Path(tempfile.mkdtemp())
user = profile / "user"
user.mkdir()
template = user / "template" / "appleworks-writer.ott"
template.parent.mkdir()
template.write_bytes(b"template")
(user / "registrymodifications.xcu").write_text(
    '<?xml version="1.0" encoding="UTF-8"?>\n'
    '<oor:items xmlns:oor="%s">\n'
    '<item oor:path="/org.openoffice.Office.Common/Misc">'
    '<prop oor:name="FirstRun" oor:op="fuse"><value>true</value></prop></item>\n'
    '<item oor:path="/org.openoffice.Office.Writer/Content/Display">'
    '<prop oor:name="KeepMe" oor:op="fuse"><value>yes</value></prop></item>\n'
    '</oor:items>\n' % OOR)

result = subprocess.run([sys.executable, tool, "--profile", str(profile)],
                        capture_output=True, text=True, timeout=30)
assert result.returncode == 0, result.stderr

root = ET.parse(user / "registrymodifications.xcu").getroot()
items = {item.get("{%s}path" % OOR): item for item in root.findall("item")}


def prop(path, name):
    for entry in items[path].findall("prop"):
        if entry.get("{%s}name" % OOR) == name:
            return entry.find("value").text
    return None


assert prop("/org.openoffice.Office.Common/Misc", "FirstRun") == "false"
assert prop("/org.openoffice.Office.Common/Misc", "SymbolStyle") == "colibre"
assert prop("/org.openoffice.Office.UI.ToolbarMode", "ActiveWriter") == "Single"
assert prop("/org.openoffice.Office.UI.ToolbarMode", "ActiveCalc") == "Single"
assert prop("/org.openoffice.Office.Writer/Content/Display", "KeepMe") == "yes"
factory = ("/org.openoffice.Setup/Office/Factories/"
           "org.openoffice.Setup:Factory['com.sun.star.text.TextDocument']")
assert prop(factory, "ooSetupFactoryTemplateFile") == template.as_uri()

import importlib.util
spec = importlib.util.spec_from_file_location("configure", tool)
configure = importlib.util.module_from_spec(spec)
spec.loader.exec_module(configure)
modules = configure.module_config_root()
if modules and (modules / "swriter" / "menubar" / "menubar.xml").is_file():
    menubar = user / "config" / "soffice.cfg" / "modules" / "swriter" / "menubar" / "menubar.xml"
    text = menubar.read_text()
    assert ".uno:PickList" in text and ".uno:ViewMenu" not in text
    menu_ns = "http://openoffice.org/2001/menu"
    root = ET.parse(menubar).getroot()
    top = [child.get("{%s}id" % menu_ns) for child in root
           if child.tag == "{%s}menu" % menu_ns]
    assert ".uno:ArrangeMenu" in top, top
    assert ".uno:ToolsMenu" in top, top
    tools = next(child for child in root
                 if child.get("{%s}id" % menu_ns) == ".uno:ToolsMenu")
    frames = [element for element in tools.iter()
              if element.get("{%s}id" % menu_ns) == ".uno:AppleWorksFramesMenu"]
    assert frames, "Frames submenu missing from Tools"
    assert frames[0].get("{%s}label" % menu_ns) == "Frames"
    commands = [element.get("{%s}id" % menu_ns) for element in frames[0].iter()
                if element.get("{%s}id" % menu_ns)]
    assert any("InsertSpreadsheet" in command for command in commands), commands
    assert any("DeleteFrame" in command for command in commands), commands

library = user / "basic" / "AppleWorks"
assert (library / "Module1.xba").is_file()
assert (library / "script.xlb").is_file()
module = (library / "Module1.xba").read_text()
assert "Sub InsertSpreadsheet" in module
assert "Sub DeleteFrame" in module
xlc = (user / "basic" / "script.xlc").read_text()
assert "AppleWorks" in xlc
print("ok    AppleWorks interface settings merge into an existing profile")

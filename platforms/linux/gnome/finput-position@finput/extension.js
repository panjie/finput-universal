import Gio from 'gi://Gio';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const xml = `<node>
  <interface name="org.finput.Position">
    <method name="GetOrigin">
      <arg type="b" direction="out" name="valid"/>
      <arg type="i" direction="out" name="x"/>
      <arg type="i" direction="out" name="y"/>
    </method>
  </interface>
</node>`;

export default class Position extends Extension {
    enable() {
        this._object = Gio.DBusExportedObject.wrapJSObject(xml, this);
        this._object.export(Gio.DBus.session, '/org/finput/Position');
    }

    disable() {
        this._object.unexport();
        this._object = null;
    }

    GetOrigin() {
        const window = global.display.get_focus_window();
        if (!window)
            return [false, 0, 0];
        // Surface coordinates include the client's transparent shadow.
        const rect = window.get_buffer_rect();
        return [true, rect.x, rect.y];
    }
}

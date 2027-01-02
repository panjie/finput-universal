import {Indicator} from './indicator.js';
import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GLib from 'gi://GLib';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import Gio from 'gi://Gio';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const frameArgs = `
      <arg type="u" name="serial"/><arg type="b" name="relative"/>
      <arg type="b" name="unknown"/><arg type="i" name="x"/>
      <arg type="i" name="y"/><arg type="i" name="height"/>
      <arg type="b" name="icon"/><arg type="i" name="widthPx"/>
      <arg type="i" name="heightPx"/><arg type="ay" name="rgba"/>
`;

const xml = `<node>
  <interface name="org.finput.Position">
    <method name="GetOrigin">
      <arg type="b" direction="out" name="valid"/>
      <arg type="i" direction="out" name="x"/>
      <arg type="i" direction="out" name="y"/>
    </method>
    <method name="Probe"><arg type="b" direction="out" name="dark"/></method>
    <signal name="ColorScheme"><arg type="b"/></signal>
    <method name="Accent"><arg type="s" direction="out"/></method>
    <signal name="AccentChanged"><arg type="s"/></signal>
    <method name="VoiceProbe"><arg type="b" direction="out"/></method>
    <method name="VoiceHide"/>
    <method name="Voice">
      <arg type="b" name="top"/><arg type="i" name="margin"/>
      <arg type="b" name="recording"/><arg type="i" name="scale"/>
      <arg type="i" name="widthPx"/><arg type="i" name="heightPx"/>
      <arg type="ay" name="rgba"/>
    </method>
    <method name="Hide"/>
    <method name="Present">${frameArgs}</method>
    <method name="PresentScaled"><arg type="i" name="scale"/>${frameArgs}</method>
    <signal name="Output"><arg type="u"/><arg type="i"/></signal>
    <signal name="Disabled"/>
    <signal name="Pointer">
      <arg type="u"/><arg type="i"/><arg type="i"/><arg type="i"/>
    </signal>
  </interface>
</node>`;

export default class Position extends Extension {
    enable() {
        this._indicator = new Indicator();
        this._voice = new Clutter.Actor({visible: false, reactive: false});
        this._voice.connect('destroy', () => { this._voice = null; });
        Main.layoutManager.addTopChrome(this._voice);
        this._voiceWatch = Gio.bus_watch_name(Gio.BusType.SESSION, 'org.finput.VoiceOverlay',
            Gio.BusNameWatcherFlags.NONE, (_bus, _name, owner) => {
                this._voiceOwner = owner;
            }, () => {
                this._voiceOwner = null;
                this._hideVoice();
            });
        this._actor = new Clutter.Actor({visible: false});
        this._actor.connect('destroy', () => { this._actor = null; });
        Main.layoutManager.addTopChrome(this._actor);
        this._actor.connect('button-press-event', (_actor, event) => {
            const button = event.get_button();
            const [x, y] = event.get_coords();
            const last = this._last;
            const twice = last && last.button === button && last.serial === this._frame?.serial &&
                event.get_time() - last.time < 400 &&
                Math.hypot(x - last.x, y - last.y) < 5;
            this._last = twice ? null : {button, x, y, time: event.get_time(), serial: this._frame?.serial};
            if (button === 1 || (button === 3 && twice))
                this._pointer(event, twice && button === 1 ? 2 : button);
            return Clutter.EVENT_STOP;
        });
        this._actor.connect('scroll-event', (_actor, event) => {
            const direction = event.get_scroll_direction();
            if (direction === Clutter.ScrollDirection.UP)
                this._pointer(event, 4);
            else if (direction === Clutter.ScrollDirection.DOWN)
                this._pointer(event, 5);
            return Clutter.EVENT_STOP;
        });
        this._actor.connect('motion-event', (_actor, event) => this._pointer(event, 0));
        this._actor.connect('leave-event', () => {
            this._pointer(null, 0);
            return Clutter.EVENT_PROPAGATE;
        });
        this._focus = global.display.connect('notify::focus-window', () => {
            this._indicator.refresh();
            // An upload or animation for the previous field can still be in flight.
            if (this._frame)
                this._retired = this._frame.serial;
            this._hide();
        });
        this._monitors = Main.layoutManager.connect('monitors-changed', () => this._place());
        this._areas = global.display.connect('workareas-changed', () => this._place());
        this._watch = Gio.bus_watch_name(Gio.BusType.SESSION, 'org.finput.Candidates',
            Gio.BusNameWatcherFlags.NONE, (_bus, _name, owner) => {
                this._retired = null;
                this._owner = owner;
            }, () => {
                this._owner = null;
                this._hide();
            });
        this._object = Gio.DBusExportedObject.wrapJSObject(xml, this);
        this._object.export(Gio.DBus.session, '/org/finput/Position');
        this._settings = new Gio.Settings({schema_id: 'org.gnome.desktop.interface'});
        this._accentChanged = this._settings.connect('changed::accent-color', () => {
            this._object.emit_signal('AccentChanged', new GLib.Variant('(s)', [this.Accent()]));
        });
        this._changed = this._settings.connect('changed::color-scheme', () => {
            this._object.emit_signal('ColorScheme', new GLib.Variant('(b)', [this.Probe()]));
        });
    }

    disable() {
        this._settings.disconnect(this._accentChanged);
        this._settings.disconnect(this._changed);
        Gio.bus_unwatch_name(this._voiceWatch);
        this._voiceOwner = null;
        this._hideVoice();
        this._voice?.destroy();
        this._indicator.destroy();
        this._settings = null;
        this._object.emit_signal('Disabled', null);
        this._object.unexport();
        Gio.bus_unwatch_name(this._watch);
        global.display.disconnect(this._focus);
        Main.layoutManager.disconnect(this._monitors);
        global.display.disconnect(this._areas);
        this._hide();
        this._actor?.destroy();
        this._actor = null;
        this._owner = null;
        this._object = null;
    }

    _pointer(event, button) {
        if (!this._owner || !this._frame)
            return Clutter.EVENT_PROPAGATE;
        const [x, y] = event ? event.get_coords() : [-1, -1];
        const [left, top] = this._actor.get_position();
        Gio.DBus.session.emit_signal(this._owner, '/org/finput/Position',
            'org.finput.Position', 'Pointer', new GLib.Variant('(uiii)',
                [this._frame.serial, button, event ? Math.floor(x - left) : -1,
                    event ? Math.floor(y - top) : -1]));
        return Clutter.EVENT_STOP;
    }

    _hide() {
        if (this._window)
            this._window.disconnect(this._moved);
        this._window = null;
        this._frame = null;
        this._last = null;
        if (!this._actor)
            return;
        this._actor.hide();
        this._actor.content = null;
    }

    _place() {
        if (!this._frame || !this._actor || !Main.layoutManager.monitors.length)
            return;
        const {relative, unknown, x, y, height, width, panelHeight} = this._frame;
        const rect = this._window.get_buffer_rect();
        const cx = x + (relative ? rect.x : 0);
        const cy = y + (relative ? rect.y : 0);
        // Window monitor membership can lag position-changed. A field can
        // also lie on the other side of a seam while the window straddles it.
        const px = unknown ? rect.x + rect.width / 2 : cx;
        const py = unknown ? rect.y + rect.height / 2 : cy;
        let distance = Infinity;
        let index = 0;
        for (const m of Main.layoutManager.monitors) {
            const dx = Math.max(m.x - px, 0, px - (m.x + m.width - 1));
            const dy = Math.max(m.y - py, 0, py - (m.y + m.height - 1));
            if (dx * dx + dy * dy < distance) {
                index = m.index;
                distance = dx * dx + dy * dy;
            }
        }
        const area = this._window.get_work_area_for_monitor(index);
        const scale = Math.min(4, Math.max(1, Math.ceil(global.display.get_monitor_scale(index))));
        if (this._frame.scale !== scale && this._frame.requested !== scale) {
            this._frame.requested = scale;
            Gio.DBus.session.emit_signal(this._owner, '/org/finput/Position',
                'org.finput.Position', 'Output',
                new GLib.Variant('(ui)', [this._frame.serial, scale]));
        }
        const right = area.x + area.width - width;
        const bottom = area.y + area.height - panelHeight;
        const left = unknown ? (area.x + right) / 2 : cx;
        let top = cy + Math.max(1, height) + 3;
        if (top > bottom)
            top = cy - panelHeight - 3;
        this._actor.set_position(Math.round(Math.max(area.x, Math.min(right, left))),
            Math.max(area.y, unknown ? bottom - 56 : Math.min(bottom, top)));
    }

    Accent() {
        return this._settings.get_string('accent-color');
    }

    VoiceProbe() {
        return this.Probe();
    }

    _hideVoice() {
        this._indicator.mic.hide();
        if (this._voice) {
            this._voice.hide();
            this._voice.content = null;
        }
    }

    VoiceHideAsync(_args, invocation) {
        if (invocation.get_sender() === this._voiceOwner)
            this._hideVoice();
        invocation.return_value(null);
    }

    VoiceAsync([top, margin, recording, scale, w, h, pixels], invocation) {
        if (invocation.get_sender() !== this._voiceOwner || scale < 1 || scale > 4 ||
            w <= 0 || h <= 0 || w > 4096 || h > 2048 || w % scale || h % scale ||
            pixels.length !== w * h * 4 || pixels.length > 16 * 1024 * 1024) {
            invocation.return_dbus_error('org.finput.InvalidFrame', 'Invalid voice frame');
            return;
        }
        try {
            const window = global.display.get_focus_window();
            const monitor = window?.get_monitor() ?? -1;
            const index = monitor >= 0 ? monitor : global.display.get_current_monitor();
            const density = Math.min(4, Math.max(1, Math.ceil(global.display.get_monitor_scale(index))));
            if (density !== scale)
                Gio.DBus.session.emit_signal(this._voiceOwner, '/org/finput/Position',
                    'org.finput.Position', 'Output', new GLib.Variant('(ui)', [0, density]));
            const area = Main.layoutManager.getWorkAreaForMonitor(index);
            const width = w / scale;
            const height = h / scale;
            const bottom = area.y + area.height - height;
            const y = top ? area.y + margin : bottom - margin;
            this._voice.content = this._texture(w, h, pixels);
            this._voice.set_size(width, height);
            this._voice.set_position(Math.round(area.x + (area.width - width) / 2),
                Math.max(area.y, Math.min(y, bottom)));
            this._indicator.mic.visible = recording;
            this._voice.show();
            invocation.return_value(null);
        } catch (error) {
            this._hideVoice();
            invocation.return_dbus_error('org.finput.RenderFailed', error.message);
        }
    }

    _texture(w, h, pixels) {
        const context = global.stage.context.get_backend().get_cogl_context();
        const texture = Cogl.Texture2D.new_from_data(context, w, h,
            Cogl.PixelFormat.RGBA_8888_PRE, w * 4, pixels);
        return Clutter.TextureContent.new_from_texture(texture, null);
    }

    Probe() {
        return this._settings.get_string('color-scheme') === 'prefer-dark';
    }

    HideAsync(_args, invocation) {
        if (invocation.get_sender() === this._owner)
            this._hide();
        invocation.return_value(null);
    }

    PresentAsync(args, invocation) {
        this._present(2, args, invocation);
    }

    PresentScaledAsync([scale, ...args], invocation) {
        this._present(scale, args, invocation);
    }

    _present(scale, args, invocation) {
        const [serial, relative, unknown, x, y, height, icon, w, h, pixels] = args;
        const window = global.display.get_focus_window();
        if (invocation.get_sender() === this._owner && serial === this._retired) {
            invocation.return_value(null);
            return;
        }
        if (invocation.get_sender() !== this._owner || !window ||
            scale < 1 || scale > 4 || w % scale || h % scale ||
            w <= 0 || h <= 0 || w > 8192 || h > 8192 ||
            pixels.length !== w * h * 4 || pixels.length > 16 * 1024 * 1024) {
            invocation.return_dbus_error('org.finput.InvalidFrame', 'Frame unavailable');
            return;
        }
        try {
            // Qt supplies premultiplied RGBA at an integer multiple of logical size.
            this._actor.content = this._texture(w, h, pixels);
            this._actor.reactive = !icon;
            this._actor.set_size(w / scale, h / scale);
            this._frame = {serial, relative, unknown, x, y, height, scale,
                width: w / scale, panelHeight: h / scale};
            if (this._window !== window) {
                if (this._window)
                    this._window.disconnect(this._moved);
                this._window = window;
                this._moved = window.connect('position-changed', () => this._place());
            }
            this._place();
            this._actor.show();
            invocation.return_value(null);
        } catch (error) {
            this._hide();
            console.error(error);
            invocation.return_dbus_error('org.finput.RenderFailed', error.message);
        }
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

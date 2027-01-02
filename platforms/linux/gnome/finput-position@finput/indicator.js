import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as PanelMenu from 'resource:///org/gnome/shell/ui/panelMenu.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';

const service = 'org.fcitx.Fcitx5';
const iface = 'org.fcitx.Fcitx.Controller1';
const modes = new Map([
    ['finput', ['中', '中文']],
    ['finput-ja', ['あ', '日本語']],
    ['finput-en', ['EN', 'English']],
    ['keyboard-us', ['US', 'English (US)']],
]);

export class Indicator {
    constructor() {
        this.button = new PanelMenu.Button(0.5, 'Finput', false);
        const box = new St.BoxLayout({style_class: 'panel-status-menu-box'});
        this.label = new St.Label({text: 'F', y_align: Clutter.ActorAlign.CENTER});
        this.mic = new St.Icon({icon_name: 'audio-input-microphone-symbolic',
            style_class: 'system-status-icon', visible: false});
        box.add_child(this.mic);
        box.add_child(this.label);
        box.add_child(PopupMenu.arrowIcon(St.Side.BOTTOM));
        this.button.add_child(box);
        this.button.hide();
        Main.panel.addToStatusArea('finput', this.button);
        this.entries = [];
        this.items = new Map();
        this.button.menu.connect('open-state-changed', (_menu, open) => {
            if (open)
                this._refreshGroup();
            else
                this.refresh();
        });
        this.button.connect('captured-event', (_button, event) => {
            if (event.type() !== Clutter.EventType.BUTTON_PRESS || event.get_button() !== 3)
                return Clutter.EVENT_PROPAGATE;
            const i = this.entries.findIndex(([id]) => id === this.current);
            if (this.entries.length)
                this.select(this.entries[(i + 1) % this.entries.length][0]);
            return Clutter.EVENT_STOP;
        });
        this.watch = Gio.bus_watch_name(Gio.BusType.SESSION, service,
            Gio.BusNameWatcherFlags.NONE, (_bus, _name, owner) => {
                this.owner = owner;
                this._refreshGroup();
                this.refresh();
            }, () => {
                this.owner = null;
                this.button.hide();
            });
        this.changed = Gio.DBus.session.signal_subscribe(service, iface,
            'InputMethodGroupsChanged', '/controller', null, Gio.DBusSignalFlags.NONE,
            () => this._refreshGroup());
        // Controller1 has no signal for per-context input method changes.
        this.timer = GLib.timeout_add(0, 800, () => {
            if (this.owner && !this.button.menu.isOpen)
                this.refresh();
            return GLib.SOURCE_CONTINUE;
        });
    }

    _call(method, arg = null) {
        return new Promise((resolve, reject) => {
            Gio.DBus.session.call(this.owner, '/controller', iface, method,
                arg === null ? null : new GLib.Variant('(s)', [arg]), null,
                Gio.DBusCallFlags.NO_AUTO_START, 1500, null, (bus, result) => {
                    try {
                        resolve(bus.call_finish(result).deepUnpack());
                    } catch (error) {
                        reject(error);
                    }
                });
        });
    }

    async _refreshGroup() {
        const owner = this.owner;
        if (!owner)
            return;
        try {
            const [group] = await this._call('CurrentInputMethodGroup');
            if (this.owner !== owner)
                return;
            const [, , , , entries] = await this._call('FullInputMethodGroupInfo', group);
            if (this.owner !== owner)
                return;
            this.button.visible = entries.some(([id]) => id === 'finput' || id.startsWith('finput-'));
            if (JSON.stringify(entries) === JSON.stringify(this.entries))
                return;
            this.entries = entries;
            const menu = this.button.menu;
            menu.removeAll();
            this.items.clear();
            for (const [id, name] of entries) {
                const item = menu.addAction(modes.get(id)?.[1] ?? name, () => this.select(id));
                this.items.set(id, item);
            }
            menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());
            const settings = Shell.AppSystem.get_default().lookup_app('finput-settings.desktop');
            if (settings)
                menu.addAction(settings.get_name(), () => settings.activate());
            this._display();
        } catch (error) {
            if (this.owner === owner)
                console.warn('Finput group:', error.message);
        }
    }

    async select(id) {
        const owner = this.owner;
        if (!owner || !this.items.has(id))
            return;
        try {
            this.button.menu.close(false);
            await this._call('SetCurrentIM', id);
            if (this.owner === owner)
                await this.refresh();
        } catch (error) {
            if (this.owner === owner)
                Main.notifyError('Finput', error.message);
        }
    }

    async refresh() {
        const owner = this.owner;
        if (!owner || this.pending)
            return;
        this.pending = true;
        try {
            const [id] = await this._call('CurrentInputMethod');
            if (this.owner === owner && !this.button.menu.isOpen && id && this.current !== id) {
                this.current = id;
                this._display();
            }
        } catch {
            // Fcitx may be restarting. The name watcher handles disconnects.
        } finally {
            this.pending = false;
        }
    }

    _display() {
        const entry = this.entries.find(([id]) => id === this.current);
        this.label.text = modes.get(this.current)?.[0] || entry?.[4]?.slice(0, 4) || 'F';
        for (const [id, item] of this.items)
            item.setOrnament(id === this.current ? PopupMenu.Ornament.DOT : PopupMenu.Ornament.NONE);
    }

    destroy() {
        this.owner = null;
        GLib.Source.remove(this.timer);
        Gio.bus_unwatch_name(this.watch);
        Gio.DBus.session.signal_unsubscribe(this.changed);
        this.button.destroy();
    }
}

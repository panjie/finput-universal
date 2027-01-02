// Appended to the private extension only. Move the real Qt window after the
// field has moved to its right side. Sample after Mutter has settled.
const place = Position.prototype._place;
Position.prototype._place = function () {
    place.call(this);
    if (this._testing && this._frame && Main.layoutManager.monitors.length === 1)
        console.log('SingleOutput', ...this._actor.get_position(), ...this._actor.get_size());
    if (this._testing || !this._frame || this._frame.x < 300)
        return;
    this._testing = true;
    const window = this._window;
    const {width: edge, height} = Main.layoutManager.monitors[0];
    const moves = [[edge - 320, 200], [edge + 100, 200], [edge - 530, height - 160]];
    moves.forEach(([x, y], i) => {
        const delay = 500 + i * 600;
        GLib.timeout_add(0, delay, () => {
            window.move_frame(true, x, y);
            return GLib.SOURCE_REMOVE;
        });
        GLib.timeout_add(0, delay + 400, () => {
            const r = window.get_buffer_rect();
            const f = this._frame;
            if (f && this._actor.visible)
                console.log('MonitorSample', r.x + f.x, r.y + f.y, ...this._actor.get_position(),
                    ...this._actor.get_size(), f.scale);
            return GLib.SOURCE_REMOVE;
        });
    });
};
const hide = Position.prototype._hide;
Position.prototype._hide = function () {
    hide.call(this);
    if (this._testing && !this._actor?.visible)
        console.log('MonitorHidden');
};

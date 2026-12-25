#!/bin/sh
. /lib/functions.sh

TRIG_DIR="/www/luci-static/resources/view/system/led-trigger"

sync_luci_triggers() {
	[ -d "$TRIG_DIR" ] || return 0

	rm -f "$TRIG_DIR"/blkdev-*.js

	local first_led
	first_led=$(ls /sys/class/leds/ 2>/dev/null | head -n 1)
	[ -n "$first_led" ] && [ -r "/sys/class/leds/$first_led/trigger" ] || return 0

	for trig in $(tr ' ' '\n' < "/sys/class/leds/$first_led/trigger" | tr -d '[]' | grep '^blkdev-'); do
		cat > "$TRIG_DIR/$trig.js" <<INNER_EOF
'use strict';
'require baseclass';
'require form';

var CBIHtmlColor = form.Value.extend({
	renderWidget: function(section_id, option_index, cfgvalue) {
		var value = (cfgvalue && /^#[0-9a-fA-F]{6}$/.test(cfgvalue)) ? cfgvalue : '#ffffff';
		var node = this.super('renderWidget', [section_id, option_index, value]);
		var textInput = node.querySelector('input');
		var self = this;

		if (textInput) {
			textInput.style.width = '7em';
			textInput.style.fontFamily = 'monospace';
			textInput.style.verticalAlign = 'middle';

			var picker = E('input', {
				'type': 'color',
				'value': value,
				'style': 'width: 3.5em; height: 2.2em; padding: 2px; margin-right: 8px; border: 1px solid #ccc; border-radius: 4px; cursor: pointer; vertical-align: middle;'
			});

			picker.addEventListener('input', function() {
				var hex = picker.value.toUpperCase();
				var uiEl = self.getUIElement(section_id);
				if (uiEl)
					uiEl.setValue(hex);
				else
					textInput.value = hex;
			});

			textInput.addEventListener('input', function() {
				if (/^#[0-9a-fA-F]{6}$/.test(textInput.value))
					picker.value = textInput.value;
			});

			textInput.parentNode.insertBefore(picker, textInput);
		}

		return node;
	}
});

return baseclass.extend({
	trigger: _('Block Device Activity (${trig#blkdev-})'),
	description: _('Flashes the LED when I/O occurs on /dev/${trig#blkdev-}'),
	kernel: true,
	addFormOptions: function(s) {
		if (s.children && s.children.some(function(c) { return c.ucioption === 'color'; })) return;
		var o = s.option(CBIHtmlColor, '_color_${trig//-/_}', _('LED Color'),
			_('Select the RGB color for multicolor LEDs (such as disk1-disk4, power, netdev).'));
		o.ucioption = 'color';
		o.modalonly = true;
		o.rmempty = true;
		o.depends('trigger', /.+/);
	}
});
INNER_EOF
	done
}

apply_led_color() {
	local cfg="$1"
	local sysfs color hex r g b

	config_get sysfs "$cfg" sysfs
	config_get color "$cfg" color

	[ -n "$sysfs" ] && [ -n "$color" ] || return 0
	[ -w "/sys/class/leds/$sysfs/color" ] || return 0

	case "$color" in
		\#[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F])
			hex="${color#\#}"
			r=$((0x${hex%????}))
			g=$((0x${hex#??} >> 8))
			b=$((0x${hex#????}))
			echo "$r $g $b" > "/sys/class/leds/$sysfs/color" 2>/dev/null
			;;
		*)
			echo "$color" > "/sys/class/leds/$sysfs/color" 2>/dev/null
			;;
	esac
}

sync_luci_triggers
config_load system
config_foreach apply_led_color led

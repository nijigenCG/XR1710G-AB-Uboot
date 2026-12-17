#!/bin/sh
# Minimal CGI endpoint for XR1710G R1 Web Rescue.
printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'

action=""
slot=""
OLDIFS="$IFS"
IFS='&'
for kv in $QUERY_STRING; do
	case "$kv" in
		action=*) action="${kv#action=}" ;;
		slot=*) slot="${kv#slot=}" ;;
	esac
done
IFS="$OLDIFS"

case "$action" in
	ping)
		printf '{"ok":true,"mode":"r1-web-rescue"}\n'
		;;
	status)
		/bin/xr-rescue status
		;;
	boot)
		case "$slot" in
			a|b) /bin/xr-rescue boot "$slot" ;;
			*) printf '{"ok":false,"error":"invalid slot"}\n' ;;
		esac
		;;
	flash)
		case "$slot" in
			a|b) ;;
			*) printf '{"ok":false,"error":"invalid slot"}\n'; exit 0 ;;
		esac
		len="${CONTENT_LENGTH:-0}"
		exec /bin/xr-rescue flash-stdin "$slot" "$len"
		;;
	reboot)
		/bin/xr-rescue reboot
		;;
	*)
		printf '{"ok":false,"error":"unknown action"}\n'
		;;
esac

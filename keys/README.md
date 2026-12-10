# Update signing key

`update_public_key.pem` is built into the firmware. The radar only installs a
update whose `manifest.json` is signed by the matching private key.

The private key never goes in this repository. It lives in the repository's
**Settings → Secrets and variables → Actions** as `UPDATE_SIGNING_KEY`, where
the Publish update workflow uses it to sign each update, and in a private backup.

Make a key pair (once):

```bash
openssl ecparam -name prime256v1 -genkey -noout -out signing-key.pem
openssl ec -in signing-key.pem -pubout -out update_public_key.pem
```

Put `update_public_key.pem` here and `signing-key.pem` in the secret. Firmware
built with `none` here has GitHub updates turned off.

Changing the key means flashing once over USB, as firmware with the old key
won't accept updates signed with the new one.

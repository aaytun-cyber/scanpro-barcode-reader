# Local HTTPS certificates

The firmware embeds the server certificate and matching private key at build time. Generate a unique pair for your device. Never reuse or publish another owner's key.

Run these commands in an OpenSSL-enabled PowerShell from the project root. Keep rootCA.key.pem outside this repository.

~~~powershell
openssl genrsa -out rootCA.key.pem 2048
openssl req -x509 -new -key rootCA.key.pem -sha256 -days 3650 -out rootCA.crt -subj "/CN=SCAN PRO Local Root CA" -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign"
openssl genrsa -out main/server_key.pem 2048
openssl req -new -key main/server_key.pem -out server.csr -subj "/CN=scanpro.local"
~~~

Create a temporary extension file with these entries:

~~~text
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=DNS:scanpro.local
~~~

Save that text to a temporary file, then sign the server certificate:

~~~powershell
openssl x509 -req -in server.csr -CA rootCA.crt -CAkey rootCA.key.pem -CAcreateserial -out main/server_cert.pem -days 825 -sha256 -extfile $env:TEMP\scanpro-server.ext
Remove-Item server.csr
~~~

Install rootCA.crt on your phone and enable full trust for it in Certificate Trust Settings. Keep rootCA.key.pem, main/server_key.pem, rootCA.crt, generated certificate profiles, and the temporary extension file private. The repository ignores generated keys, certificates, profiles, and build output; do not force-add them.

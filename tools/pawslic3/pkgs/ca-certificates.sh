# Mozilla's root certificates (Ubuntu's ca-certificates) as one PEM file for curl/Mbed TLS:
# share/ca-certificates/cacert.pem, the path libcurl is built with (pkgs/curl.sh, CURL_CA_BUNDLE)
mkdir -p "$PS_STAGE/share/ca-certificates"
cat "$S"/usr/share/ca-certificates/mozilla/*.crt > "$PS_STAGE/share/ca-certificates/cacert.pem"
test "$(grep -c 'BEGIN CERTIFICATE' "$PS_STAGE/share/ca-certificates/cacert.pem")" -gt 100

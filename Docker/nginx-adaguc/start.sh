#!/bin/sh
export > /etc/envvars
trap "sv stop crond; sv stop nginx; exit" TERM

if [ ! -f /cert/dhparam.pem ]; then
    echo "Initializing standard ffdhe2048 DH parameters."
    # Use a predefined safe-prime group instead of searching for a new prime.
    openssl genpkey -genparam -algorithm DH \
        -pkeyopt group:ffdhe2048 -out /cert/dhparam.pem
fi

if [ ! -f /cert/privkey.pem ]; then
    echo "No SSL certificate found."
    echo "Generating self-signed certificate"
    ( set -x; openssl req -x509 -nodes -days 365 -newkey rsa:2048 -subj '/CN=*/O=C3S-MAGIC/C=EU' -keyout /cert/privkey.pem -out /cert/fullchain.pem )
fi

runsvdir /etc/service &
sh /certbot.sh
wait

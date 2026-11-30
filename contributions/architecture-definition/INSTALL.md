# Installation instructions for Linux Ubuntu / Debian based systems 

## Zenoh installation

See <https://zenoh.io/docs/getting-started/installation/>

Add Eclipse Zenoh public key to apt keyring

```
$ curl -L https://download.eclipse.org/zenoh/debian-repo/zenoh-public-key | sudo gpg --dearmor --yes --output /etc/apt/keyrings/zenoh-public-key.gpg
```

Add Eclipse Zenoh private repository to the sources list:

```
$ echo "deb [signed-by=/etc/apt/keyrings/zenoh-public-key.gpg] https://download.eclipse.org/zenoh/debian-repo/ /" | sudo tee -a /etc/apt/sources.list > /dev/null
$ sudo apt update
```

Install Zenoh:

```
$ sudo apt install zenoh
```

Then you can check the Zenoh router with this command:

```
$ zenohd
```

## Node.js and npm installation

The PoC uses Node.js v22.23.1 (LTS) and Node Package Manager (npm) 10.9.8
 
See <https://nodejs.org/en/download>

update apt

```
curl -sL https://deb.nodesource.com/setup_22.x | sudo -E bash -
```

Install nodeJs

```
sudo apt install nodejs
```

Check the version of Node.js, v22.23.1 (LTS) expected

```
node -v
```

Check the version of npm, 10.9.8 expected

```
npm -v
```


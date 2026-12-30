{{/* Servers of one kind on different machines where there are enough. */}}
{{- define "databases.apart" -}}
affinity:
  podAntiAffinity:
    preferredDuringSchedulingIgnoredDuringExecution:
      - weight: 100
        podAffinityTerm:
          topologyKey: kubernetes.io/hostname
          labelSelector:
            matchLabels:
              app.kubernetes.io/name: {{ .name }}
              app.kubernetes.io/instance: {{ .root.Release.Name }}
{{- end -}}

{{/* A name for each server, as in its certificate and its scripts; the servers of a kind find each
other before they are ready. */}}
{{- define "databases.service" -}}
apiVersion: v1
kind: Service
metadata:
  name: {{ .server }}
  labels:
    app.kubernetes.io/name: {{ .name }}
    app.kubernetes.io/instance: {{ .root.Release.Name }}
spec:
  clusterIP: None
  publishNotReadyAddresses: true
  selector:
    app.kubernetes.io/name: {{ .name }}
    app.kubernetes.io/instance: {{ .root.Release.Name }}
    server: {{ .server }}
  ports:
    - {name: {{ .portName }}, port: {{ .port }}}
{{- end -}}

{{- define "databases.container-security" -}}
allowPrivilegeEscalation: false
capabilities:
  drop: [ALL]
{{- end -}}

{{- define "databases.pod-security" -}}
runAsNonRoot: true
runAsUser: 999
runAsGroup: {{ .group }}
fsGroup: {{ .group }}
seccompProfile:
  type: RuntimeDefault
{{- end -}}

{{/*
The component's config: the generated files/node-config.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "node-config.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/node-config.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}

{{/* Instances on different machines where there are enough. */}}
{{- define "node-config.apart" -}}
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
